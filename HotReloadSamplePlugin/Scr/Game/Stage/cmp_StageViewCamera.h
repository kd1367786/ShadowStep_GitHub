#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <SimpleMath.h>

#include "Scr/Common/Camera/cmp_Camera.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
struct cmp_StageViewCamera : public cmp_Camera
{
	struct RoutePoint
	{
		DirectX::SimpleMath::Vector3 position = DirectX::SimpleMath::Vector3(0.0f, 12.0f, -18.0f);
		DirectX::SimpleMath::Vector3 lookAt = DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f);
		float fovDeg = 55.0f;
		// この点から次の点へ移動する秒数。最後の点では使いません。
		float segmentSeconds = 2.0f;
		// 同じGroup内は補間移動、Groupが変わる境目はワープします。
		int groupId = 0;
	};

	enum FinishSignalTiming : int
	{
		// 最終フレームを評価した直後、カメラを解放する前に終了信号を出します。
		FinishSignal_BeforeCameraRelease = 0,
		// カメラを無効化 / 解放した後に終了信号を出します。旧挙動です。
		FinishSignal_AfterCameraRelease = 1,
	};

	// 基本設定。
	bool m_playOnSceneStart = false;
	bool m_loop = false;
	bool m_holdLastFrameAfterFinish = false;
	bool m_disableCameraWhenFinished = true;
	float m_playbackSpeed = 1.0f;
	bool m_useSmoothStep = true;
	// Point間の距離に応じて時間を自動配分し、軌道全体を等速にする。
	// Smooth StepをOFFにすると、完全な等速移動になります。
	bool m_useEqualSpeedByDistance = false;
	float m_equalSpeedTotalSeconds = 5.0f;

	// 終了通知。Playノードから開始した場合は、開始したNodeGraphのEntityへ返します。
	bool m_emitFinishSignal = true;
	std::string m_finishSignalKey = "StageViewCamera.Finished";
	int m_finishSignalTiming = FinishSignal_BeforeCameraRelease;

	// スキップ。ステージ開始の見渡し演出を、2周目以降に毎回見せられると苦痛なので既定でON。
	// 押されたら軌道の最終フレームへ飛ばし、通常どおり終了信号を出す。
	// これで「カメラ終了→IrisOut→復帰」という既存のNodeGraphの流れをそのまま使える。
	bool m_allowSkip = true;
	int m_skipKey = 13; // VK_RETURN
	// 再生開始直後の押しっぱなしで即スキップされないようにする猶予。
	float m_skipGuardSeconds = 0.20f;
	bool m_showSkipHint = true;
	std::string m_skipHintText = "Enter でスキップ";
	// スキップ時にだけ出す信号。演出の後始末を短くしたい時にNodeGraphから拾える。
	std::string m_skipSignalKey = "StageViewCamera.Skipped";

	// 軌道。
	std::vector<RoutePoint> m_route;

	// 円軌道プリセット作成用。保存対象にしておくと調整途中の値が残ります。
	DirectX::SimpleMath::Vector3 m_presetCenter = DirectX::SimpleMath::Vector3::Zero;
	float m_presetLookHeight = 1.5f;
	float m_presetRadius = 18.0f;
	float m_presetHeight = 10.0f;
	float m_presetStartYawDeg = -130.0f;
	float m_presetEndYawDeg = 130.0f;
	float m_presetDuration = 5.0f;
	int m_presetPointCount = 5;

	// 実行時状態。
	bool m_playing = false;
	bool m_finished = false;
	bool m_runtimeAutoPlayed = false;
	bool m_runtimeCameraValid = false;
	bool m_runtimeFinishSignalPending = false;
	bool m_previewInEditor = false;
	float m_runtimeElapsed = 0.0f;
	float m_runtimeTotalSeconds = 0.0f;
	DirectX::SimpleMath::Matrix m_runtimeCameraWorld = DirectX::SimpleMath::Matrix::Identity;
	DirectX::SimpleMath::Vector3 m_runtimeCameraPosition = DirectX::SimpleMath::Vector3::Zero;
	DirectX::SimpleMath::Vector3 m_runtimeLookAt = DirectX::SimpleMath::Vector3::Zero;
	ECS::Entity m_runtimeSignalReceiver{};
	// この再生がスキップで終わったか。Inspector表示と、スキップ信号の二重発火防止に使う。
	bool m_runtimeSkipped = false;
	// 前フレームに使った軌道の Group。Group が替わる = ワープ（瞬間移動）なので、
	// FSR3 / フレーム生成 / TAA の履歴を捨てる合図に使う（sys_StageViewCamera）。
	bool m_runtimeRouteGroupValid = false;
	int m_runtimeRouteGroup = 0;

	cmp_StageViewCamera()
	{
		cameraPriority = 5000;
		enabled = false;
		EnsureDefaultRoute();
	}

	~cmp_StageViewCamera() override = default;

	void EnsureDefaultRoute()
	{
		if (!m_route.empty()) return;

		RoutePoint a{};
		a.position = DirectX::SimpleMath::Vector3(-14.0f, 10.0f, -18.0f);
		a.lookAt = DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f);
		a.fovDeg = 58.0f;
		a.segmentSeconds = 2.5f;
		a.groupId = 0;

		RoutePoint b{};
		b.position = DirectX::SimpleMath::Vector3(0.0f, 14.0f, -20.0f);
		b.lookAt = DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f);
		b.fovDeg = 55.0f;
		b.segmentSeconds = 2.5f;
		b.groupId = 0;

		RoutePoint c{};
		c.position = DirectX::SimpleMath::Vector3(14.0f, 10.0f, -18.0f);
		c.lookAt = DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f);
		c.fovDeg = 58.0f;
		c.segmentSeconds = 2.5f;
		c.groupId = 0;

		m_route = { a, b, c };
	}

	void ResetRuntime()
	{
		m_runtimeRouteGroupValid = false;
		m_playing = false;
		m_finished = false;
		m_runtimeCameraValid = false;
		m_runtimeFinishSignalPending = false;
		m_previewInEditor = false;
		m_runtimeElapsed = 0.0f;
		m_runtimeTotalSeconds = 0.0f;
		m_runtimeSignalReceiver = {};
		m_runtimeSkipped = false;
		ClearActiveCameraIfOwned();
	}

	void RequestPlay(ECS::Entity signalReceiver = {}, bool restartFromBeginning = true, bool editorPreview = false)
	{
		if (m_route.size() < 2)
		{
			m_playing = false;
			m_finished = true;
			m_runtimeCameraValid = false;
			m_runtimeFinishSignalPending = true;
			m_runtimeSignalReceiver = signalReceiver;
			m_runtimeSkipped = false;
			return;
		}

		if (m_playing && !restartFromBeginning)
		{
			return;
		}

		enabled = true;
		m_playing = true;
		m_finished = false;
		m_runtimeCameraValid = false;
		m_runtimeFinishSignalPending = false;
		m_previewInEditor = editorPreview;
		m_runtimeElapsed = 0.0f;
		m_runtimeTotalSeconds = 0.0f;
		m_runtimeSignalReceiver = signalReceiver;
		m_runtimeSkipped = false;
		m_runtimeRouteGroupValid = false;
		projectionDirty = true;
	}

	void RequestStop(bool finish = false)
	{
		m_playing = false;
		m_finished = finish;
		m_previewInEditor = false;
		if (!m_holdLastFrameAfterFinish)
		{
			m_runtimeCameraValid = false;
			ClearActiveCameraIfOwned();
		}
		if (finish)
		{
			m_runtimeFinishSignalPending = true;
		}
	}

	bool IsWarpSegment(size_t index) const
	{
		if (index + 1 >= m_route.size()) return false;
		return m_route[index].groupId != m_route[index + 1].groupId;
	}

	float CalculateSegmentDistance(size_t index) const
	{
		if (index + 1 >= m_route.size() || IsWarpSegment(index)) return 0.0f;
		DirectX::SimpleMath::Vector3 delta = m_route[index + 1].position - m_route[index].position;
		const float d = delta.Length();
		return std::isfinite(d) ? (std::max)(0.0f, d) : 0.0f;
	}

	float CalculateRouteDistance() const
	{
		if (m_route.size() < 2) return 0.0f;
		float total = 0.0f;
		for (size_t i = 0; i + 1 < m_route.size(); ++i)
		{
			total += CalculateSegmentDistance(i);
		}
		return total;
	}

	float CalculateSegmentSeconds(size_t index) const
	{
		if (index + 1 >= m_route.size() || IsWarpSegment(index)) return 0.0f;

		if (m_useEqualSpeedByDistance)
		{
			const float totalDistance = CalculateRouteDistance();
			if (totalDistance > 0.0001f)
			{
				const float totalSeconds = (std::max)(0.001f, m_equalSpeedTotalSeconds);
				const float segmentDistance = CalculateSegmentDistance(index);
				return (std::max)(0.001f, totalSeconds * (segmentDistance / totalDistance));
			}
		}

		return (std::max)(0.001f, m_route[index].segmentSeconds);
	}

	float CalculateTotalSeconds() const
	{
		if (m_route.size() < 2) return 0.0f;
		float total = 0.0f;
		for (size_t i = 0; i + 1 < m_route.size(); ++i)
		{
			total += CalculateSegmentSeconds(i);
		}
		return total;
	}

	void BakeEqualSpeedIntoSegmentSeconds()
	{
		if (m_route.size() < 2) return;
		const bool oldEqual = m_useEqualSpeedByDistance;
		m_useEqualSpeedByDistance = true;
		for (size_t i = 0; i + 1 < m_route.size(); ++i)
		{
			if (IsWarpSegment(i)) continue;
			m_route[i].segmentSeconds = CalculateSegmentSeconds(i);
		}
		m_useEqualSpeedByDistance = oldEqual;
	}

	void BuildCirclePreset()
	{
		const int count = std::clamp(m_presetPointCount, 2, 32);
		const float duration = (std::max)(0.001f, m_presetDuration);
		m_equalSpeedTotalSeconds = duration;
		const float segment = duration / static_cast<float>(count - 1);
		const float startRad = DirectX::XMConvertToRadians(m_presetStartYawDeg);
		const float endRad = DirectX::XMConvertToRadians(m_presetEndYawDeg);
		const DirectX::SimpleMath::Vector3 lookAt = m_presetCenter + DirectX::SimpleMath::Vector3(0.0f, m_presetLookHeight, 0.0f);

		m_route.clear();
		m_route.reserve(static_cast<size_t>(count));
		for (int i = 0; i < count; ++i)
		{
			const float t = (count <= 1) ? 0.0f : static_cast<float>(i) / static_cast<float>(count - 1);
			const float yaw = startRad + (endRad - startRad) * t;
			RoutePoint p{};
			p.position = m_presetCenter + DirectX::SimpleMath::Vector3(std::sin(yaw) * m_presetRadius, m_presetHeight, std::cos(yaw) * m_presetRadius);
			p.lookAt = lookAt;
			p.fovDeg = fovDeg;
			p.segmentSeconds = segment;
			p.groupId = 0;
			m_route.push_back(p);
		}
		if (!m_route.empty())
		{
			m_route.back().segmentSeconds = segment;
		}
	}

	void DrawRoutePointEditor(size_t index);


	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_StageViewCamera = ECS::cmp_StageViewCamera;

void Register_cmp_StageViewCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
