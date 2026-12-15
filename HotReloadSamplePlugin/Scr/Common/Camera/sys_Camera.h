#pragma once

#include <cstdint>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_Camera final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PreDraw);
	}

	void PreDraw(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_Camera = ECS::sys_Camera;

namespace CameraBlendRuntime
{
	using BlendRequestId = uint64_t;

	// NodeGraphから、現在の描画カメラ位置を始点にして指定EntityのCameraへ滑らかに切り替える。
	// EntityのTransformや各CameraComponentのRuntime座標は変更しない。
	BlendRequestId RequestBlendTo(ECS::Entity targetEntity, float durationSeconds, bool easeInOut, bool disableOtherCamerasWhenFinished);
	void CancelBlend();
	bool IsBlendActive();
	bool IsBlendRequested();
	// 現在のBlend要求が指定EntityをTargetにしているか。演出ECSが他Camera要求による上書きを検出するために使う。
	bool IsBlendTarget(ECS::Entity targetEntity);

	// NodeGraph の「Blend完了までOUT待機」が、秒数推測ではなく実際のCamera Blend完了を待つための汎用Request ID。
	bool IsBlendRequestPending(BlendRequestId requestId);
	bool IsBlendRequestCompleted(BlendRequestId requestId);
}

namespace CameraEditorPreviewRuntime
{
	// InspectorのImGuiから、Edit中のGame画面だけを指定ECS Camera視点に切り替える。
	// Play中のCamera選択やEntity Transformは変更しない。
	void RequestEditorPreview(ECS::Entity targetEntity);
	void StopEditorPreview();
	bool IsEditorPreviewEnabled();
	bool IsEditorPreviewTarget(ECS::Entity targetEntity);
}

void Register_sys_Camera(HotReload::HostContext& host, HotReload::SceneContext& scene);
