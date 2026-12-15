#include "Framework/Graphics/Renderer/FrameRenderer.h"
#include "Framework/Core/Logger.h"
#include <FidelityFX/host/ffx_frameinterpolation.h>
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/Core/CpuTimer.h"
#include "Framework/Environment/EnvironmentController.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include "Framework/Core/AppMath.h"
#include "Framework/Core/FrameLimiter.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Debug/Win32DebugExceptionFilter.h"
#include "Framework/Graphics/Upscaling/TemporalJitter.h"
#include "Framework/HotReload/HotReloadPluginLocator.h"
#include "Framework/Platform/Win32AppWindow.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Environment/SolarPosition.h"
#include "Framework/Environment/WeatherProfile.h"
#include "Framework/Shader/DeferredLightingShader/DeferredLightingFullscreenPass.h"
#include "Framework/Shader/SSRShader/ScreenSpaceReflectionFullscreenPass.h"
#include <exception>
#include "Framework/HotReload/HotReloadDllManager.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Graphics/RayTracing/DxrReflection.h"

namespace
{
	bool MatrixNearlyEqualForMotionVector(const DirectX::XMFLOAT4X4& a, const DirectX::XMFLOAT4X4& b, float eps = 1.0e-5f)
	{
		const float* av = &a._11;
		const float* bv = &b._11;
		for (int i = 0; i < 16; ++i)
		{
			if (std::fabs(av[i] - bv[i]) > eps)
			{
				return false;
			}
		}
		return true;
	}

	// シーン深度を読む時の状態。HZB 構築 (Compute) とポスト処理 (Pixel) の両方から読む。
	constexpr D3D12_RESOURCE_STATES kSceneDepthReadState =
		D3D12_RESOURCE_STATE_DEPTH_READ |
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
		D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
}

void FrameRenderer::RenderFrame(FrameContext& ctx)
{
	RenderScene(ctx);
	PrepareUpscale(ctx);
	RenderGameComposite(ctx);
	RenderBloomAndOverlays(ctx);
	RenderEditorPreview(ctx);
}

// 3D シーン (GBuffer / 影 / 不透明・半透明) をオフスクリーン RT へ描く。
void FrameRenderer::RenderScene(FrameContext& ctx)
{
	ID3D12GraphicsCommandList* cmd = ctx.cmd;
	GpuScopedSection _gpuMain(Dx12Device::Instance().GetGpuProfiler(), cmd, "Main3D");
	Debug::CpuScope _gpuMainCpu("App/Main3D");

	const D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv = m_sceneRT.GetRtv();
	const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_internalDsvHeap
		? m_internalDsvHeap->GetCPUDescriptorHandleForHeapStart()
		: Dx12Device::Instance().GetDepthStencilView();
	BeginSceneTargets(cmd, sceneRtv, dsv);

	// SceneManager::Update() はフレーム開始前に済ませている。
	// ここでは描画用のカメラ確定・Scene描画だけを行う。
	UpdateFrameCamera(ctx);
	InvalidateTemporalHistoryForFrame(ctx);
	Camera* activeCam = const_cast<Camera*>(ctx.camForFrame);
	ApplyTemporalJitter(activeCam);

	Debug::CpuScope _cpuHzbSetupScope("App/Main3D/from HZB setup to end");
	SetupHzbOcclusionForFrame();
	PublishFrameProjection(ctx, activeCam);

	// PROJECT1_GPU_PROFILE_LOG=1 の時だけ、影・深度プリパス・不透明描画の AS/MS 起動数を数える（カリングの効き確認用）。
	Dx12Device::Instance().GetGpuProfiler().BeginPipelineStats(cmd);
	DrawSceneGeometry(ctx, sceneRtv, dsv);
	Dx12Device::Instance().GetGpuProfiler().EndPipelineStats(cmd);

	// HZB 構築は Compute なので NON_PIXEL_SHADER_RESOURCE も要る。
	// 遷移を増やさないよう、読み取り系をまとめた状態でここから使う。
	const D3D12_GPU_DESCRIPTOR_HANDLE depthSrv = TransitionSceneDepthForRead(cmd, kSceneDepthReadState);
	m_sceneRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
	Debug::CpuScope _cpuDeferredScope("App/Main3D/from DeferredLighting to end");
	DrawDeferredLighting(cmd, depthSrv);
	BuildHzbForNextFrame(cmd, depthSrv);
	DispatchShadowQueries(cmd);
	TransitionSceneDepth(cmd, D3D12_RESOURCE_STATE_DEPTH_WRITE);

	// 半透明/エフェクトを重ねる前の不透明カラーを取っておき、重ねた後との差から FSR3 reactive マスクを作る。
	CaptureFsr3ReactiveOpaqueColor(cmd);
	{ GpuScopedSection _gpuForward(Dx12Device::Instance().GetGpuProfiler(), cmd, "ForwardAfterDeferred"); Debug::CpuScope _cpuScope("App/RenderForwardAfterDeferred"); ShaderManager::Instance().Standard().RenderForwardAfterDeferred(); }
	// Effekseer管理描画。Defaultは従来の一括Draw、Shader Mode付きCueだけ専用RTで個別合成する。
	{ Debug::CpuScope _cpuScope("App/Effekseer::Draw"); EffekseerManagerDX12::Instance().Draw(cmd, sceneRtv, dsv); }
	Dx12Device::Instance().InvalidateCbvSrvUavHeapCache();
	GenerateFsr3ReactiveMask(cmd);

	m_sceneRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void FrameRenderer::TransitionInternalDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state)
{
	if (!m_internalDepth || m_internalDepthState == state)
		return;
	D3D12_RESOURCE_BARRIER b{};
	b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	b.Transition.pResource = m_internalDepth.Get();
	b.Transition.StateBefore = m_internalDepthState;
	b.Transition.StateAfter = state;
	b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	cmd->ResourceBarrier(1, &b);
	m_internalDepthState = state;
}

void FrameRenderer::TransitionSceneDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state)
{
	if (m_internalDepth)
		TransitionInternalDepth(cmd, state);
	else
		Dx12Device::Instance().TransitionDepth(cmd, state);
}

D3D12_GPU_DESCRIPTOR_HANDLE FrameRenderer::TransitionSceneDepthForRead(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state)
{
	TransitionSceneDepth(cmd, state);
	if (!m_internalDepth)
		return Dx12Device::Instance().GetDepthSrvGpuHandle();
	D3D12_GPU_DESCRIPTOR_HANDLE srv{};
	if (m_internalDepthSrvIndex != UINT32_MAX)
		srv = gSrvAllocator.GetGpuHandle(m_internalDepthSrvIndex);
	return srv;
}

void FrameRenderer::BeginSceneTargets(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
	const float sceneClear[4] = { 0.0f, 0.0f, 0.1f, 1.0f };
	m_sceneRT.Clear(sceneClear, cmd);

	// 内部深度を使う場合はここでクリアする。device BeginFrame ではクリアされない。
	if (m_internalDepth)
	{
		TransitionInternalDepth(cmd, D3D12_RESOURCE_STATE_DEPTH_WRITE);
		cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
	}

	cmd->OMSetRenderTargets(1, &sceneRtv, FALSE, &dsv);
	// 内部解像度のビューポート/シザー。scene RTサイズ。
	D3D12_VIEWPORT sceneVp{};
	sceneVp.Width = static_cast<float>(m_internalWidth);
	sceneVp.Height = static_cast<float>(m_internalHeight);
	sceneVp.MaxDepth = 1.0f;
	cmd->RSSetViewports(1, &sceneVp);
	const D3D12_RECT sceneScissor{ 0, 0, static_cast<LONG>(m_internalWidth), static_cast<LONG>(m_internalHeight) };
	cmd->RSSetScissorRects(1, &sceneScissor);

	// ポストプロセス用ブルームマスクは BaseScene::Draw() のBright描画フェーズで扱う。
	// ここでBeginRitしない。StandardShader::Begin() がBrightターゲットをクリアしてしまうため。
}

void FrameRenderer::UpdateFrameCamera(FrameContext& ctx)
{
	{ Debug::CpuScope _cpuScope("App/Effekseer::Update"); EffekseerManagerDX12::Instance().Update(ctx.effectDeltaSeconds); }
	// Edit中は、ECSのLight/LOD/RenderTransformが距離判定を始める前に
	// このフレームのFreeCameraを一度公開する。従来はScene Cameraが後段で確定した後に
	// FreeCameraへ戻していたため、描画カメラとライト選択用カメラが食い違っていた。
	if (!ctx.runGameSimulation && m_editorHooks.preDrawFreeCamera)
	{
		m_editorHooks.preDrawFreeCamera();
	}

	// Scene側のCamera/Lightを更新した後、最後にEditor PreDrawを通して
	// Edit中の最終描画カメラをFreeCameraへ確定する。
	{ Debug::CpuScope _cpuScope("App/SceneManager::PreDraw"); SceneManager::Instance().PreDraw(); }
	if (m_editorHooks.preDrawEditor)
	{
		Debug::CpuScope _cpuScope("App/Main3D/EditorPreDraw");
		m_editorHooks.preDrawEditor();
	}

	// ECS/NodeGraph が SceneManager::Update() 中に要求したPlainFog設定を、同じフレームの描画前に反映する。
	// これがないと、特にエディタモードではコンポーネント値がGameビューへ反映されないことがある。
	{ Debug::CpuScope _cpuScope("App/Main3D/ApplyPlainFog"); ApplyRuntimePlainFogSettingRequests(); }

	// アクティブカメラの変化は、PreDraw後の確定済みカメラで検出する。
	ctx.camForFrame = Camera::GetActiveCamera();
	// FreeCameraもObject/Componentカメラと同じ描画カメラ確定後の経路で扱う。
	// ここでは履歴リセットやジッター停止などの特別扱いはしない。
	// 静的オブジェクトはカメラ由来MVだけを使い、Gizmo/Inspectorなどで実際に動いた
	// オブジェクトだけ後段でObject MVを重ねて、編集時の残像と不要な輪郭震えを両立して抑える。
	ctx.editorFreeCameraFrame = m_editorHooks.isFreeCameraActive && m_editorHooks.isFreeCameraActive();
}

void FrameRenderer::InvalidateTemporalHistoryForFrame(FrameContext& ctx)
{
	// PointFogが完全に消えたフレームだけ、TAA/FSR3へ残っている古い霧の
	// 再投影履歴を破棄する。Fog Transition中のdensity変化ではリセットせず、
	// Volume数が変わった瞬間だけ処理するので演出の安定性は維持する。
	const uint32_t pointFogCountThisFrame = RuntimePlainFogSettings::GetSettings().pointFogCount;
	if (m_hasPreviousPointFogCount && pointFogCountThisFrame != m_previousPointFogCount)
	{
		m_hasPrevViewProj = false;
		m_fsrResetHistoryThisFrame = true;
		InvalidateTemporalHistories();
	}
	m_previousPointFogCount = pointFogCountThisFrame;
	m_hasPreviousPointFogCount = true;

	// tra/lod を独立ステージとして描くフレームでは、本編Sceneを描かない。
	// その状態でTAA/FSR3/SSGIなどの履歴を使うと、前Sceneの色や深度が
	// 背面に残像として見えるため、毎フレーム履歴を破棄する。
	if (!SceneManager::Instance().ShouldDrawMainSceneLayer())
	{
		m_hasPrevViewProj = false;
		m_prevActiveCamera = nullptr;
		m_fsrResetHistoryThisFrame = true;
		InvalidateTemporalHistories();
	}

	ctx.cameraCutThisFrame = (ctx.camForFrame != m_prevActiveCamera);
	// 同じカメラのままの瞬間移動もカメラカットとして扱う。
	// 周回カメラのワープなどで履歴を持ち越すと、前の視点と次の視点の間を FSR3 の再構築と
	// フレーム生成が補間してしまい、引き伸ばされた残像や点滅になる。
	//   ・動かした側からの明示的な要求（RuntimeDisplaySettings::RequestTemporalHistoryReset）
	//   ・位置 / 向き / 視野角が1フレームで大きく変わった（要求し忘れた瞬間移動の保険）
	const bool requestedReset = RuntimeDisplaySettings::ConsumeTemporalHistoryResetRequest();
	const bool discontinuity = DetectCameraDiscontinuity(ctx.camForFrame);
	if (!ctx.cameraCutThisFrame && (requestedReset || discontinuity))
	{
		ctx.cameraCutThisFrame = true;
		m_fsrResetHistoryThisFrame = true;
	}
	if (ctx.cameraCutThisFrame)
	{
		m_prevActiveCamera = ctx.camForFrame;
		// カメラカット時は全テンポラル履歴を無効化する。FSR3/TAA/SSGI/GTAOデノイズ対象。
		m_hasPrevViewProj = false;
		InvalidateTemporalHistories();
	}

	// FSR3/TAA/SSGI/GTAO用の基本リセットは、カメラ切替・初回・設定変更時だけ行う。
	m_fsrResetHistoryThisFrame = m_fsrResetHistoryThisFrame || !m_hasPrevViewProj;
}

bool FrameRenderer::DetectCameraDiscontinuity(const Camera* cam)
{
	if (!cam)
	{
		m_hasPrevCutCheck = false;
		return false;
	}

	const auto& world = cam->GetCameraMatrix();
	const auto& proj = cam->GetProjMatrix();
	DirectX::XMFLOAT3 position(world._41, world._42, world._43);
	DirectX::XMFLOAT3 forward(world._31, world._32, world._33);
	const float forwardLength = std::sqrt(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
	const float fovY = proj._22 > 1.0e-6f ? 2.0f * std::atan(1.0f / proj._22) : 0.0f;
	const bool valid = std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
		std::isfinite(forwardLength) && forwardLength > 1.0e-6f && std::isfinite(fovY) && fovY > 0.0f;
	if (!valid)
	{
		m_hasPrevCutCheck = false;
		return false;
	}
	forward.x /= forwardLength;
	forward.y /= forwardLength;
	forward.z /= forwardLength;

	bool cut = false;
	if (m_hasPrevCutCheck)
	{
		// 通常の操作・演出カメラでは1フレームでここまで変わらない値。越えたら瞬間移動とみなす。
		constexpr float kMaxMoveMetersPerFrame = 12.0f;
		const float kMinForwardDot = std::cos(DirectX::XMConvertToRadians(40.0f));
		constexpr float kMaxFovYChangeRadians = 0.35f; // 約20度

		const float dx = position.x - m_prevCutCheckPosition.x;
		const float dy = position.y - m_prevCutCheckPosition.y;
		const float dz = position.z - m_prevCutCheckPosition.z;
		const float moved = std::sqrt(dx * dx + dy * dy + dz * dz);
		const float forwardDot =
			forward.x * m_prevCutCheckForward.x + forward.y * m_prevCutCheckForward.y + forward.z * m_prevCutCheckForward.z;
		cut = moved > kMaxMoveMetersPerFrame ||
			forwardDot < kMinForwardDot ||
			std::fabs(fovY - m_prevCutCheckFovY) > kMaxFovYChangeRadians;
	}

	m_prevCutCheckPosition = position;
	m_prevCutCheckForward = forward;
	m_prevCutCheckFovY = fovY;
	m_hasPrevCutCheck = true;
	return cut;
}

void FrameRenderer::ApplyTemporalJitter(Camera* activeCam)
{
	// FSR3だけでなく、等倍描画のTAAにもサブピクセルジッターを与える。
	// 以前はNative TAAが同じ画素位置だけを蓄積していたため、細い輪郭・遠景・斜面を安定化できなかった。
	const bool fsr3JitterActive = activeCam && IsFsr3PassActive();
	const bool nativeTaaJitterActive = activeCam && m_enableTAA && !fsr3JitterActive;
	// 後で戻すため、ジッターなし投影行列を保存する。
	m_savedProjNoJitter = DirectX::SimpleMath::Matrix::Identity;
	m_appliedJitterThisFrame = false;
	if (!fsr3JitterActive && !nativeTaaJitterActive)
	{
		// テンポラルAAを使わない場合だけoffsetを0にする。
		m_prevJitterPixels = DirectX::XMFLOAT2(0.0f, 0.0f);
		m_currJitterPixels = DirectX::XMFLOAT2(0.0f, 0.0f);
		return;
	}

	uint32_t jitterPhaseCount = TemporalJitter::GetTaaJitterPhaseCount();
	if (fsr3JitterActive)
	{
		const int32_t fsrPhaseCount = ffxFsr3UpscalerGetJitterPhaseCount(
			static_cast<int32_t>(m_internalWidth), static_cast<int32_t>(m_displayWidth));
		jitterPhaseCount = static_cast<uint32_t>(std::max(fsrPhaseCount, 1));
	}

	const auto calculateJitter = [&]()
	{
		return fsr3JitterActive
			? TemporalJitter::CalcFsr3JitterPixels(m_jitterIndex, m_internalWidth, m_displayWidth)
			: TemporalJitter::CalcTaaJitterPixels(m_jitterIndex);
	};

	if (m_fsrResetHistoryThisFrame)
	{
		// 初回フレームまたはカメラカット時はprev==currにし、誤った速度を出さない。
		m_jitterIndex = 0;
		m_currJitterPixels = calculateJitter();
		m_prevJitterPixels = m_currJitterPixels;
	}
	else
	{
		m_prevJitterPixels = m_currJitterPixels;
		m_currJitterPixels = calculateJitter();
	}
	m_jitterIndex = (m_jitterIndex + 1u) % std::max(jitterPhaseCount, 1u);
	m_savedProjNoJitter = activeCam->GetProjMatrix();
	activeCam->SetProjectionMatrix(TemporalJitter::ApplyToProjection(
		m_savedProjNoJitter, m_currJitterPixels, m_internalWidth, m_internalHeight));
	m_appliedJitterThisFrame = true;
}

void FrameRenderer::SetupHzbOcclusionForFrame()
{
	// 前フレームの終わりに作った Hi-Z を Meshlet カリングへ渡す。
	// カメラカット直後は前フレームの深度が当てにならないので必ず止める。
	auto& standard = ShaderManager::Instance().Standard();

	// 解像度や縮小率が変わったらここで作り直す。
	// 描画中に作り直すと実行中のコマンドが参照しているテクスチャを解放してしまうため、
	// フレーム先頭で GPU を待ってから入れ替える。作り直しは resize / 設定変更時だけ。
	const uint32_t hzbDivisor = std::clamp<uint32_t>(m_hzbResolutionDivisor, 1u, 8u);
	const bool wantHzb = m_hzbOcclusionEnabled && m_internalWidth > 0 && m_internalHeight > 0;
	const bool needsHzbInit =
		wantHzb &&
		(!m_hzbOcclusion.IsReady() ||
			m_hzbInitializedWidth != m_internalWidth ||
			m_hzbInitializedHeight != m_internalHeight ||
			m_hzbOcclusion.GetResolutionDivisor() != hzbDivisor);

	if (needsHzbInit)
	{
		// 作り直したフレームは履歴なし扱いにしてカリングを止める。
		standard.SetHzbOcclusion(nullptr, 0, 0, 0, DirectX::XMMatrixIdentity(), false);
		m_hzbHasHistory = false;
		Dx12Device::Instance().WaitForGpu();

		const bool initialized = m_hzbOcclusion.Init(m_internalWidth, m_internalHeight, hzbDivisor);
		m_hzbInitializedWidth = initialized ? m_internalWidth : 0;
		m_hzbInitializedHeight = initialized ? m_internalHeight : 0;
	}

	const bool hzbUsable =
		wantHzb &&
		m_hzbHasHistory &&
		!m_fsrResetHistoryThisFrame &&
		m_hzbOcclusion.HasValidHistory();

	standard.SetHzbOcclusion(
		m_hzbOcclusion.GetResource(),
		m_hzbOcclusion.GetWidth(),
		m_hzbOcclusion.GetHeight(),
		m_hzbOcclusion.GetMipCount(),
		DirectX::XMLoadFloat4x4(&m_hzbViewProj),
		hzbUsable,
		m_hzbConservativeScale);

	m_hzbCullingActiveThisFrame = standard.IsHzbOcclusionActive();
}

void FrameRenderer::PublishFrameProjection(FrameContext& ctx, Camera* activeCam)
{
	// SetToShaderはPreDraw中に一度呼ばれているが、ここでジッター付き投影へ差し替えたので、
	// カメラ定数も同じ投影行列で更新し直す。
	if (activeCam)
	{
		ShaderManager::Instance().Standard().SetTemporalJitterPixels(m_currJitterPixels, m_prevJitterPixels);
		activeCam->SetToShader();
	}

	// GTAOは深度バッファからビュー空間位置を復元するため、
	// このフレームの3D描画で実際に使った投影行列を渡す。
	const DirectX::SimpleMath::Matrix projection =
		activeCam ? activeCam->GetProjMatrix() : DirectX::SimpleMath::Matrix::Identity;
	DirectX::XMStoreFloat4x4(&ctx.gtaoProjectionForFrame, DirectX::XMMatrixTranspose(projection));
	DirectX::XMStoreFloat4x4(&ctx.gtaoInvProjectionForFrame, DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, projection)));
	ctx.hasGtaoProjectionForFrame = true;
	ctx.hasGtaoInvProjectionForFrame = true;
}

// 不透明 Lit を GBuffer へ描く (Deferred の Geometry パス)。
void FrameRenderer::DrawSceneGeometry(FrameContext& ctx, D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
	ID3D12GraphicsCommandList* cmd = ctx.cmd;
	// Time of Day本体はフレーム前半ですでに反映済み。Editorだけ再計算すると、
	// 時刻状態の更新順差でPlayと異なる影強度になるため、
	// ここでは両モードとも同じ経路でShadow設定だけを確定する。
	ApplyShadowSettingsToStandardShader(false);

	const FLOAT gbufferNormalClear[4] = { 0.5f, 0.5f, 1.0f, 1.0f };
	const FLOAT gbufferMaterialClear[4] = { 0.0f, 1.0f, 1.0f, 0.0f };
	const FLOAT gbufferBlackClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	const FLOAT gbufferPbrExtraClear[4] = { 1.5f, 1.0f, 0.0f, 0.0f };
	m_gbufferNormalRoughnessRT.Clear(gbufferNormalClear, cmd);
	m_gbufferMaterialRT.Clear(gbufferMaterialClear, cmd);
	m_gbufferEmissiveRT.Clear(gbufferBlackClear, cmd);
	m_gbufferAlbedoRT.Clear(gbufferBlackClear, cmd);
	m_gbufferPbrExtraRT.Clear(gbufferPbrExtraClear, cmd);

	// StandardShaderが一致するビューポート/シザーを設定できるよう、実際のRTサイズを渡す。
	auto& standard = ShaderManager::Instance().Standard();
	standard.SetOutputTargets(sceneRtv, dsv, m_internalWidth, m_internalHeight);
	standard.SetGBufferTargets(
		m_gbufferNormalRoughnessRT.GetRtv(),
		m_gbufferMaterialRT.GetRtv(),
		m_gbufferEmissiveRT.GetRtv(),
		m_gbufferAlbedoRT.GetRtv(),
		m_gbufferPbrExtraRT.GetRtv());
	standard.SetDeferredGeometryPassEnabled(true);
	// スカイボックスはジッター付き投影からピクセルごとのレイを復元する。
	// Begin() の前に現在のジッターを渡し、カメラ回転時に空が揺れず、
	// 無限遠として安定して見えるようにする。
	standard.SetTemporalJitterPixels(m_currJitterPixels, m_prevJitterPixels);
	standard.ResetObjectVelocityCandidateThisFrame();
	DirectX::XMFLOAT3 dxrRegistrationCameraPos{};
	if (standard.TryGetSceneCameraPosition(dxrRegistrationCameraPos))
	{
		DxrReflection::InstanceRef().BeginScene(m_dxrReflectionSettings, dxrRegistrationCameraPos);
	}
	else
	{
		DxrReflection::InstanceRef().BeginScene();
	}

	{ Debug::CpuScope _cpuScope("App/Main3D/StandardShader::Begin"); standard.Begin(); }
	const double sceneDrawStartMs = CpuTimer::NowMs();
	if (SceneManager::Instance().ShouldDrawMainSceneLayer())
	{
		SceneManager::Instance().Draw();
	}
	// シーン遷移/ロード演出用の一時World。
	// tra_*.json / lod_*.json に置いた3Dモデルや3D描画ECSはここで描く。
	SceneManager::Instance().DrawTransitionScene3D();
	ctx.sceneDrawMs = CpuTimer::NowMs() - sceneDrawStartMs;
	{ Debug::CpuScope _cpuScope("App/Main3D/StandardShader::End"); standard.End(); }
	ctx.hasObjectVelocityCandidatesThisFrame = standard.HasObjectVelocityCandidateThisFrame();
	standard.SetDeferredGeometryPassEnabled(false);

	m_gbufferNormalRoughnessRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_gbufferMaterialRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_gbufferEmissiveRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_gbufferAlbedoRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_gbufferPbrExtraRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void FrameRenderer::DrawDeferredLighting(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv)
{
	GpuScopedSection _gpuDeferred(Dx12Device::Instance().GetGpuProfiler(), cmd, "DeferredLighting");
	auto& standard = ShaderManager::Instance().Standard();
	standard.UpdateLightTileMasks();
	m_deferredLightingPass.Draw(
		cmd,
		m_sceneRT.GetRtv(),
		standard.GetSceneCameraCbGpuAddress(),
		standard.GetLightCbGpuAddress(),
		m_gbufferAlbedoTex.GetSrvGpuHandle(),
		m_gbufferNormalRoughnessTex.GetSrvGpuHandle(),
		m_gbufferMaterialTex.GetSrvGpuHandle(),
		m_gbufferEmissiveTex.GetSrvGpuHandle(),
		depthSrv,
		standard.GetShadowMapSrvGpuHandle(),
		standard.GetIrradianceMapSrvGpuHandle(),
		standard.GetPrefilteredEnvMapSrvGpuHandle(),
		standard.GetBrdfLutSrvGpuHandle(),
		m_gbufferPbrExtraTex.GetSrvGpuHandle(),
		standard.GetPointShadowMapSrvGpuHandle(),
		m_internalWidth,
		m_internalHeight);
}

void FrameRenderer::BuildHzbForNextFrame(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv)
{
	// シーン深度がまだ読める状態のうちに Hi-Z を作っておく。
	// これを使うのは「次の」フレームの Meshlet カリング。
	// 同一フレームの深度は自分自身を描く前には存在しないため、1フレーム遅れで運用する。
	m_hzbHasHistory = false;

	DirectX::XMMATRIX sceneViewProj{};
	if (!m_hzbOcclusionEnabled || depthSrv.ptr == 0 || !m_hzbOcclusion.IsReady() ||
		!ShaderManager::Instance().Standard().GetSceneViewProjRaw(sceneViewProj))
		return;

	GpuScopedSection _gpuHzb(Dx12Device::Instance().GetGpuProfiler(), cmd, "HZB_Build");
	if (m_hzbOcclusion.Build(cmd, depthSrv))
	{
		// 判定は必ずこの行列で行う必要があるので、深度と対にして覚えておく。
		DirectX::XMStoreFloat4x4(&m_hzbViewProj, sceneViewProj);
		m_hzbHasHistory = true;
	}
}

void FrameRenderer::DispatchShadowQueries(ID3D12GraphicsCommandList* cmd)
{
	// ゲームプレイの日向判定。シャドウマップを描き終えた後、ECS が積んだ判定点のぶんだけ引く。
	// 描画とまったく同じ ComputeShadow を使うので、
	// 「見た目は日陰なのに判定は日向」が原理的に起きない。
	// ライトを何灯増やしても1ディスパッチのままなのも、物理レイ方式との違い。
	m_shadowQueryLastCount = 0;
	if (!m_shadowQueryEnabled || !m_shadowQuery.IsReady())
		return;
	const uint32_t queryCount = RuntimeShadowQuery::GetPendingCount();
	if (queryCount == 0)
		return;

	auto& standard = ShaderManager::Instance().Standard();
	// 太陽高度から「太陽が判定に効く度合い」を作る。
	// 地平線をまたぐ瞬間に判定がカクッと切り替わらないよう、少しなだらかにする。
	const float sunHeight = standard.GetLightData().timeOfDayParams.y;
	const float sunAboveHorizon = std::clamp((sunHeight + 0.03f) / 0.06f, 0.0f, 1.0f);

	GpuScopedSection _gpuShadowQuery(Dx12Device::Instance().GetGpuProfiler(), cmd, "ShadowQuery");
	if (m_shadowQuery.Dispatch(
		cmd,
		RuntimeShadowQuery::GetPendingData(),
		queryCount,
		sunAboveHorizon,
		standard.GetShadowMapSrvGpuHandle(),
		standard.GetPointShadowMapSrvGpuHandle(),
		standard.GetSceneCameraCbGpuAddress(),
		standard.GetLightCbGpuAddress(),
		RuntimeShadowQuery::GetFrameIndex()))
	{
		m_shadowQueryLastCount = queryCount;
	}
}

void FrameRenderer::CaptureFsr3ReactiveOpaqueColor(ID3D12GraphicsCommandList* cmd)
{
	m_fsr3ReactiveOpaqueCopiedThisFrame = false;
	m_fsr3ReactiveGeneratedThisFrame = false;
	if (!m_fsr3ReactiveMaskEnabled || !IsFsr3PassActive() || !EnsureFsr3ReactiveTargets())
		return;

	GpuScopedSection _gpuOpaqueCopy(Dx12Device::Instance().GetGpuProfiler(), cmd, "FSR3_ReactiveOpaqueCopy");
	m_sceneRT.Transition(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE);
	m_fsr3OpaqueColorRT.Transition(cmd, D3D12_RESOURCE_STATE_COPY_DEST);
	cmd->CopyResource(m_fsr3OpaqueColorRT.GetResource(), m_sceneRT.GetResource());
	m_fsr3OpaqueColorRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	m_sceneRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
	m_fsr3ReactiveOpaqueCopiedThisFrame = true;
}

void FrameRenderer::GenerateFsr3ReactiveMask(ID3D12GraphicsCommandList* cmd)
{
	if (!m_fsr3ReactiveOpaqueCopiedThisFrame)
		return;

	// 不透明のみ と 半透明/エフェクト込み の差から reactive マスクを作る。
	GpuScopedSection _gpuReactive(Dx12Device::Instance().GetGpuProfiler(), cmd, "FSR3_ReactiveMask");
	m_sceneRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_fsr3ReactiveRT.Transition(cmd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	m_fsr3ReactiveGeneratedThisFrame = m_fsr3.GenerateReactiveMask(
		cmd,
		m_fsr3OpaqueColorRT.GetResource(),
		m_sceneRT.GetResource(),
		m_fsr3ReactiveRT.GetResource(),
		m_internalWidth,
		m_internalHeight);
	m_fsr3ReactiveRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	Dx12Device::Instance().InvalidateCbvSrvUavHeapCache();
}

// モーションベクトル・ジッター・FSR3 用の行列と履歴を準備する。
void FrameRenderer::PrepareUpscale(FrameContext& ctx)
{
	auto& cmd = ctx.cmd;
	GpuScopedSection _gpuUpscale(Dx12Device::Instance().GetGpuProfiler(), cmd, "UpscalePrep");
	Debug::CpuScope _gpuUpscaleCpu("App/UpscalePrep");

	// 注意:
	// フレーム開始時に取得したカメラを使う。ここで再取得しない。
	// エディタでは同一フレーム中にアクティブカメラがGame表示とEditor表示で切り替わることがあり、
	// テンポラル履歴が壊れて全画面の細かな揺れに見える。
	const Camera* cam = ctx.camForFrame ? ctx.camForFrame : Camera::GetActiveCamera();

	// 重要:
	// このエンジンは転置済み行列をHLSLへ列優先としてアップロードし、mul(v, M) で乗算する。
	// MotionVectors_PS.hlslも同じレイアウトを前提とするため、ViewProjとInvViewProjは転置済みで保存する。
	const DirectX::XMMATRIX viewProjRow = cam ? static_cast<DirectX::XMMATRIX>(cam->GetCameraViewMatrix() * cam->GetProjMatrix()) : DirectX::XMMatrixIdentity();
	MotionVectorMatrices matrices{};
	DirectX::XMStoreFloat4x4(&matrices.invViewProj, DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, viewProjRow)));
	DirectX::XMStoreFloat4x4(&matrices.viewProj, DirectX::XMMatrixTranspose(viewProjRow));
	matrices.prevViewProj = m_hasPrevViewProj ? m_prevViewProj : matrices.viewProj; // 初回フレームまたはカット時はモーションを0にする。

	const bool needMotionVector =
		m_enableTAA ||
		(m_ssrSettings.enable && m_enableSSRTemporal) ||
		(m_ssgiSettings.enable && m_enableSSGITemporal) ||
		(m_gtaoSettings.enable && m_enableGTAOTemporal) ||
		IsFsr3PassActive();
	const bool cameraMovedForMotionVector = !MatrixNearlyEqualForMotionVector(matrices.viewProj, matrices.prevViewProj);
	const bool drawCameraMotionVectors = cameraMovedForMotionVector || ctx.cameraCutThisFrame || m_appliedJitterThisFrame || m_fsrResetHistoryThisFrame;
	const bool drawObjectMotionVectors =
		needMotionVector &&
		m_enableObjectMotionVectors &&
		(!m_autoSkipObjectMotionVectorsWhenStatic || ctx.hasObjectVelocityCandidatesThisFrame || ctx.cameraCutThisFrame);

	// TAA/FSR3/SSR Temporal/SSGI Temporal/GTAO Temporal がすべて無効なら、MV RTを触らない。
	const double motionVectorStartMs = CpuTimer::NowMs();
	if (needMotionVector) DrawMotionVectors(ctx, matrices, drawCameraMotionVectors, drawObjectMotionVectors);
	ctx.motionVectorMs = needMotionVector ? (CpuTimer::NowMs() - motionVectorStartMs) : 0.0;

	// Depth -> DSV。次フレームで安全に使える状態へ戻す。
	TransitionSceneDepth(cmd, D3D12_RESOURCE_STATE_DEPTH_WRITE);

	// 前フレーム行列を保存する。HLSL用に転置済み。
	m_prevViewProj = matrices.viewProj;
	m_hasPrevViewProj = true;
	m_prevActiveCamera = cam;

	// UIピッキングなど後続のCPU処理用に、ジッターなし投影へ戻す。
	// ジッターを入れた同じカメラへ戻す。ここでアクティブカメラを再取得しない。
	if (m_appliedJitterThisFrame)
	{
		if (Camera* jitteredCam = const_cast<Camera*>(cam)) jitteredCam->SetProjectionMatrix(m_savedProjNoJitter);
		m_appliedJitterThisFrame = false;
	}
}

// カメラの動きによるモーションベクトル (深度から) と、動いた物体の速度の重ね描き。
void FrameRenderer::DrawMotionVectors(FrameContext& ctx, const MotionVectorMatrices& matrices, bool drawCamera, bool drawObjects)
{
	auto& cmd = ctx.cmd;
	GpuScopedSection _gpuMV(Dx12Device::Instance().GetGpuProfiler(), cmd, "MotionVectors");

	// 深度: DEPTH_WRITE -> DEPTH_READ + PIXEL_SRV
	TransitionInternalDepth(cmd, D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_motionVectorsRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
	const std::array<float, 4> clearMV = { 0.0f, 0.0f, 0.0f, 0.0f };
	cmd->ClearRenderTargetView(m_motionVectorsRT.GetRtv(), clearMV.data(), 0, nullptr);

	// 1) カメラのみのMV。深度ベース。
	if (drawCamera && m_internalDepthSrvIndex != UINT32_MAX)
	{
		m_motionVectorsPass.Draw(
			cmd, gSrvAllocator.GetGpuHandle(m_internalDepthSrvIndex), m_motionVectorsRT.GetRtv(),
			matrices.invViewProj, matrices.viewProj, matrices.prevViewProj,
			m_currJitterPixels, m_prevJitterPixels, m_internalWidth, m_internalHeight);
	}

	// 2) オブジェクト速度の重ね描き。必要な時だけ実行する。
	// 静的なシーンではカメラ由来MVだけで十分だが、EditorのFreeCamera中でも
	// Gizmo/Inspectorで動かしたEntityにはObject MVが必要。ここを一律停止すると
	// 動かしたモデルの旧位置がTAA/FSR3履歴へ残り、残像として見える。
	if (drawObjects)
	{
		D3D12_CPU_DESCRIPTOR_HANDLE mvDsv = Dx12Device::Instance().GetDepthStencilView();
		if (m_internalDsvHeap)
		{
			mvDsv = m_internalDsvHeap->GetCPUDescriptorHandleForHeapStart();
			mvDsv.ptr += Dx12Device::Instance().GetDevice()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV); // 2番目 = READ_ONLY_DEPTH
		}
		auto& standard = ShaderManager::Instance().Standard();
		standard.SetOutputTargets(m_motionVectorsRT.GetRtv(), mvDsv, m_internalWidth, m_internalHeight);
		standard.BeginVelocity(matrices.prevViewProj, m_currJitterPixels, m_prevJitterPixels, m_internalWidth, m_internalHeight);
		if (SceneManager::Instance().ShouldDrawMainSceneLayer()) SceneManager::Instance().DrawMotionVectors();
		standard.EndVelocity();
	}

	m_motionVectorsRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
}

// Deferred Lighting / SSR / SSGI / GTAO / Fog / FSR3 を合成し、ゲーム画面 RT を作る。
void FrameRenderer::RenderGameComposite(FrameContext& ctx)
{
	ID3D12GraphicsCommandList* cmd = ctx.cmd;
	GpuScopedSection _gpuGame(Dx12Device::Instance().GetGpuProfiler(), cmd, "GameComposite");
	Debug::CpuScope _gpuGameCpu("App/GameComposite");

	// 画面空間の深度エフェクトは、3Dの深度/カラーが完了した後、
	// FSR3/アップスケールの前に実行する。FSR3後に行うと内部深度と出力カラーがずれる。
	const D3D12_GPU_DESCRIPTOR_HANDLE depthSrv = TransitionSceneDepthForRead(cmd, kSceneDepthReadState);
	const bool hasDepthSrv = depthSrv.ptr != 0;
	const bool contactShadowDebugViewActive = (m_contactShadowDebugMode != 0);
	const bool temporalDtSpike = IsTemporalDtSpike();
	// Edit中はEntity/Transformを直接変更できる一方、ゲーム用Object Motion Vectorは停止している。
	// その状態でSSGI/GTAOの履歴を再利用すると、古い深度・AOが蓄積して画面全体が暗くなる。
	// TAA/FSR3は維持し、照明系の履歴だけ毎フレーム現在画像から作り直す。
	const bool temporalLightingReset = m_fsrResetHistoryThisFrame || temporalDtSpike ||
		(!ctx.runGameSimulation && ctx.editorFreeCameraFrame);

	// DXR反射 → SSGI → GTAO → ボリュームフォグ → 平面フォグ → 地面インジケーター の順で、シーンカラーをping-pongしながら重ねる。
	PostPassContext post = MakePostPassContext(ctx, depthSrv, hasDepthSrv, temporalLightingReset, &m_sceneRT, &m_sceneTex);
	RenderDxrReflectionPass(post);
	if (!contactShadowDebugViewActive)
	{
		// SSGIは暗くされる前のLitシーンを読む必要があるため、GTAOより先に実行する。
		RenderSsgiPass(post);
		RenderGtaoPass(post);
		RenderVolumetricFogPass(post);
		RenderPlainFogPass(post);
		// 霧の後に足す: 光芒やグレアは目・レンズの中で起きる光なので、霧で霞ませない。
		RenderSunGlarePass(post);
		RenderGroundIndicatorPass(post);
	}

	// FSR3を使わない時だけ軽量TAAを適用する。
	// FSR3 Upscaler自体がテンポラル蓄積を行うため、その直前に独自TAAを重ねると
	// 同じ履歴を二重に蓄積し、カメラ移動やオブジェクト移動時の残像が増える。
	if (m_enableTAA && !IsFsr3PassActive())
	{
		RenderTaaPass(post, ctx.cameraCutThisFrame || temporalDtSpike);
	}

	StoreTemporalDepthHistory(cmd, depthSrv, hasDepthSrv);
	m_motionVectorsRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

	// 実際にアップスケールする場合と、Frame Generation 用に Native AA で回す場合だけFSR3パスを実行する。
	m_fsr3FrameGenInputsThisFrame = false;
	if (IsFsr3PassActive())
		RenderFsr3Upscale(ctx, *post.colorRT);
	else
		CopySceneToGameScreen(cmd, *post.colorRT, *post.colorTex);

	// 次フレームではAnimated Detailの継続状態を比較し、切替時だけ履歴をリセットする。
	m_hadAnimatedDetailUvLastFrame = ShaderManager::Instance().Standard().HasAnimatedDetailUvThisFrame();

	// ここまでで、このフレームのFSR3/テンポラル履歴リセット要求は消費済み。
	// この後のImGuiで変更された設定は、次フレームのために再度trueを立てられる。
	m_fsrResetHistoryThisFrame = false;

	// GameScreenRTには解決済みの3Dシーンカラーだけが入っている。
	// Bloomが2D/UIスプライトをサンプルしないよう、Bloom前にSRVへ遷移する。
	m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

bool FrameRenderer::IsTemporalDtSpike() const
{
	// Alt-Tab、ヒッチ、急なFPS低下など、200ms を超えるフレームは不連続として扱う。
	return static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds()) > 0.20f;
}

bool FrameRenderer::AnimatedDetailUvStateChanged() const
{
	// Animated UV が始まった / 止まった瞬間だけ true。継続中に毎フレーム履歴を捨てると、
	// テンポラル蓄積が効かなくなり、海以外の輪郭まで全画面でちらつく。
	return m_resetFsrHistoryOnAnimatedDetail &&
		(ShaderManager::Instance().Standard().HasAnimatedDetailUvThisFrame() != m_hadAnimatedDetailUvLastFrame);
}

// 地面投影インジケーター（視界コーン / 攻撃予告 / 影の範囲）。
// 霧の後に置く。ゲームプレイ上「見えないと困る」表示なので霧で霞ませない。
// Bloom より前なので、攻撃予告の輪は Bloom に拾われて光って見える。
void FrameRenderer::RenderGroundIndicatorPass(PostPassContext& post)
{
	if (!m_groundIndicatorEnabled || !m_groundIndicator.IsReady() || !post.hasDepthSrv) return;
	const uint32_t indicatorCount = RuntimeGroundIndicators::GetCount();
	if (indicatorCount == 0) return;

	GpuScopedSection _gpuIndicator(Dx12Device::Instance().GetGpuProfiler(), post.cmd, "GroundIndicator");
	post.colorRT->Transition(post.cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_sceneIndicatorRT.Transition(post.cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	auto& standard = ShaderManager::Instance().Standard();
	if (m_groundIndicator.Draw(
		post.cmd,
		post.colorTex,
		post.depthSrv,
		m_sceneIndicatorRT.GetRtv(),
		post.cameraInvProj,
		post.cameraInvView,
		m_internalWidth,
		m_internalHeight,
		RuntimeGroundIndicators::GetData(),
		indicatorCount,
		standard.GetShadowMapSrvGpuHandle(),
		standard.GetPointShadowMapSrvGpuHandle(),
		standard.GetSceneCameraCbGpuAddress(),
		standard.GetLightCbGpuAddress()))
	{
		SetPostPassOutput(post, m_sceneIndicatorRT, m_sceneIndicatorTex);
	}
}

void FrameRenderer::RenderTaaPass(PostPassContext& post, bool discontinuousFrame)
{
	TemporalAccumulationShader::Settings temporalSettings{};
	temporalSettings.enable = true;
	temporalSettings.historyWeight = m_taaHistoryWeight;
	temporalSettings.depthReject = m_temporalDepthReject;
	temporalSettings.clampStrength = 1.0f;
	temporalSettings.clampMargin = m_temporalClampMargin;
	temporalSettings.motionReject = m_temporalMotionReject;
	temporalSettings.reactiveFactor = std::clamp(m_temporalReactiveFactor, 0.05f, 0.25f);
	temporalSettings.debugMode = m_temporalDebugMode;
	// TAAはカメラ切替・dtスパイク・アニメ詳細UVの切替時だけリセットする。
	// FreeCamera移動中もTAA履歴は残し、角・ジャギーを抑える。
	const bool taaForceReset = discontinuousFrame || AnimatedDetailUvStateChanged();
	ApplyTemporalHistoryPass(post.cmd, "TAA", post.colorRT, post.colorTex, m_taaTemporalHistory, temporalSettings, post.depthSrv, post.hasDepthSrv, taaForceReset);
}

// すべてのテンポラル読み取り後に現在深度を保存し、次フレームで再投影履歴を深度リジェクトできるようにする。
void FrameRenderer::StoreTemporalDepthHistory(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv, bool hasDepthSrv)
{
	m_temporalDepthHistoryValid = false;
	if (!hasDepthSrv || !m_temporalAccumulation.IsReady()) return;

	m_temporalDepthHistoryRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
	if (m_temporalAccumulation.CopyDepth(cmd, depthSrv, m_temporalDepthHistoryRT.GetRtv(), m_internalWidth, m_internalHeight))
	{
		m_temporalDepthHistoryRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_temporalDepthHistoryValid = true;
	}
}

void FrameRenderer::CopySceneToGameScreen(ID3D12GraphicsCommandList* cmd, RenderTarget& sceneColorRT, Texture& sceneColorTex)
{
	if (m_internalWidth != m_displayWidth || m_internalHeight != m_displayHeight)
	{
		// FSR3なしで内部解像度と出力解像度が異なる場合、CopyResourceでは切り抜き/ずれが起きる。
		// どのrenderScaleでも中央が合うよう、フルスクリーンblitを使う。
		sceneColorRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		ShaderManager::Instance().PostProcess().DrawToRtv(&sceneColorTex, m_gameScreenRT.GetRtv(), m_displayWidth, m_displayHeight, nullptr);
		return;
	}
	// 高速パス。同サイズコピー。
	sceneColorRT.Transition(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE);
	m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_COPY_DEST);
	cmd->CopyResource(m_gameScreenRT.GetResource(), sceneColorRT.GetResource());
	m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
}

FrameRenderer::Fsr3CameraParams FrameRenderer::ResolveFsr3CameraParams(const Camera* cam)
{
	// FSR3再構築用カメラパラメータ。標準的な左手系Perspective投影行列からfovY/near/farを算出する。
	Fsr3CameraParams params{};
	if (cam)
	{
		const auto& P = cam->GetProjMatrix();
		const float m22 = P._22;
		if (m22 > 0.0f)
			params.fovY = 2.0f * atanf(1.0f / m22);
		const float A = P._33;
		const float B = P._43;
		if (fabsf(A) > 1e-6f)
		{
			params.nearZ = -B / A;
			if (fabsf(A - 1.0f) > 1e-6f)
				params.farZ = params.nearZ * (A / (A - 1.0f));
		}
	}

	// FSR3検証では極端に小さいnear planeを避けることが推奨されている。
	// アップスケーラ入力だけをクランプする。カメラ描画は実際のnearをそのまま使う。
	const float nearClamped = std::max(params.nearZ, 0.05f);
	if (!m_fsr3LoggedConfig)
	{
		Debug::Logger::Instance().Info(
			"FSR3",
			"Camera params for FSR: near=%.4f (clamped=%.4f) far=%.2f fovY=%.2fdeg",
			params.nearZ, nearClamped, params.farZ, params.fovY * 180.0f / 3.14159265f);
		if (nearClamped != params.nearZ)
		{
			Debug::Logger::Instance().Warn(
				"FSR3",
				"cameraNear is very low (%.4f). Consider using near>=0.1 for better depth precision.",
				params.nearZ);
		}
		m_fsr3LoggedConfig = true;
	}
	params.nearZ = nearClamped;
	if (params.farZ <= params.nearZ)
		params.farZ = params.nearZ + 1.0f;
	return params;
}

float FrameRenderer::ResolveFsr3Sharpness() const
{
	if (m_fsrSharpnessOverrideEnable)
		return std::clamp(m_fsrSharpnessOverride, 0.0f, 1.0f);
	// renderScale < 1.0 では自然に画像が柔らかくなるので、内部解像度が低いほど強める。
	// 1.0固定にするとAO/ノイズが強調されて汚く見える。
	if (m_renderScale >= 0.90f) return 0.10f;
	if (m_renderScale >= 0.85f) return 0.14f;
	if (m_renderScale >= 0.75f) return 0.20f;
	return 0.28f;
}

void FrameRenderer::RenderFsr3Upscale(FrameContext& ctx, RenderTarget& sceneColorRT)
{
	ID3D12GraphicsCommandList* cmd = ctx.cmd;
	GpuScopedSection _gpuFSR3(Dx12Device::Instance().GetGpuProfiler(), cmd, "FSR3_Upscale");

	// FidelityFXへ渡す状態と一致するよう、カラーと深度のSRVはNON_PIXELだけにする。compute読み取り用。
	sceneColorRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	TransitionSceneDepth(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

	// 大きなdtスパイクはテンポラルアップスケーラを不安定にする。報告するフレーム時間は最大100msにクランプする。
	const float dtSec = std::clamp(static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()), 0.0f, 0.10f);
	const bool resetForAnimatedDetail = AnimatedDetailUvStateChanged();
	const bool reset = m_fsrResetHistoryThisFrame || IsTemporalDtSpike() || resetForAnimatedDetail;

	// このフレームの描画/ジッターで使った同じカメラを使う。
	// 再取得すると別のアクティブカメラを返す可能性がある (エディタ/ゲーム切替など)。
	// その場合FSR再構築が壊れ、全画面の揺れやジャンプに見える。
	const Fsr3CameraParams camera = ResolveFsr3CameraParams(ctx.camForFrame ? ctx.camForFrame : Camera::GetActiveCamera());

	// FSR3へ渡すジッターはレンダー解像度のピクセル単位、つまり内部解像度基準にする。
	// 出力ピクセルへスケールすると、renderScaleが下がるほど実効ジッターが大きくなり、細かな揺れとして見える。
	const bool ok = m_fsr3.Dispatch(
		cmd,
		sceneColorRT.GetResource(),
		m_internalDepth ? m_internalDepth.Get() : Dx12Device::Instance().GetDepthResource(),
		m_motionVectorsRT.GetResource(),
		m_gameScreenRT.GetResource(),
		m_internalWidth, m_internalHeight,
		dtSec,
		reset,
		camera.nearZ,
		camera.farZ,
		camera.fovY,
		1.0f,
		true,
		ResolveFsr3Sharpness(),
		m_currJitterPixels.x,
		m_currJitterPixels.y,
		m_fsr3ReactiveGeneratedThisFrame ? m_fsr3ReactiveRT.GetResource() : nullptr);
	// FidelityFX のバックエンドは自前の CBV/SRV/UAV ヒープをコマンドリストへ設定する。
	// エンジン側の「バインド済みヒープ」キャッシュを捨て、後続パスで必ず張り直させる。
	Dx12Device::Instance().InvalidateCbvSrvUavHeapCache();

	if (!m_fsr3LoggedFirstDispatch)
	{
		Debug::Logger::Instance().Info(
			"FSR3",
			"Dispatch first call: internal=%ux%u -> output=%ux%u (dt=%.3fms, reset=%d)",
			m_internalWidth, m_internalHeight, m_displayWidth, m_displayHeight, dtSec * 1000.0f, reset ? 1 : 0);
		m_fsr3LoggedFirstDispatch = true;
	}
	static bool s_loggedAnimatedDetailReset = false;
	if (resetForAnimatedDetail && !s_loggedAnimatedDetailReset)
	{
		Debug::Logger::Instance().Info(
			"FSR3",
			"Animated normal/height UV state changed. Resetting FSR3 history once; continuous animation keeps temporal accumulation active.");
		s_loggedAnimatedDetailReset = true;
	}

	if (!ok)
	{
		Debug::Logger::Instance().Error("FSR3", "Dispatch failed: %s", m_fsr3.GetLastError());
		// フォールバック。アップスケールなしでコピーする。
		sceneColorRT.Transition(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE);
		m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_COPY_DEST);
		cmd->CopyResource(m_gameScreenRT.GetResource(), sceneColorRT.GetResource());
	}
	else if (m_fsr3FrameGenEnabled && m_fsr3FrameGen.IsReady())
	{
		SubmitFsr3FrameGenInputs(dtSec, reset, camera);
	}

	m_gameScreenRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
}

// Upscaler が書き出した dilated depth / dilated MV / reconstructed prev depth を
// 補間入力として渡しておく。実際の補間は Present 内で SwapChain がコールバックして行う。
void FrameRenderer::SubmitFsr3FrameGenInputs(float dtSec, bool reset, const Fsr3CameraParams& camera)
{
	const auto& dev = Dx12Device::Instance();
	Fsr3FrameGenerator::FrameInputs fgInputs{};
	fgInputs.dilatedDepth = m_fsr3.GetDilatedDepth();
	fgInputs.dilatedDepthDesc = m_fsr3.GetDilatedDepthDesc();
	fgInputs.dilatedMotionVectors = m_fsr3.GetDilatedMotionVectors();
	fgInputs.dilatedMotionVectorsDesc = m_fsr3.GetDilatedMotionVectorsDesc();
	fgInputs.reconstructedPrevNearestDepth = m_fsr3.GetReconstructedPrevNearestDepth();
	fgInputs.reconstructedPrevNearestDepthDesc = m_fsr3.GetReconstructedPrevNearestDepthDesc();
	fgInputs.hudlessColor = m_fsr3HudlessRT.GetResource();
	fgInputs.renderW = m_internalWidth;
	fgInputs.renderH = m_internalHeight;
	fgInputs.dtSeconds = dtSec;
	fgInputs.reset = reset;
	fgInputs.cameraNear = camera.nearZ;
	fgInputs.cameraFar = camera.farZ;
	fgInputs.cameraFovYRadians = camera.fovY;
	// バックバッファは Tonemap 済み。SDR は sRGB ガンマ、HDR10 は PQ でエンコードされている。
	const bool hdr10 = dev.IsHDR10OutputEnabled();
	fgInputs.transferFunction = hdr10 ? FFX_BACKBUFFER_TRANSFER_FUNCTION_PQ : FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
	fgInputs.minLuminance = 0.0f;
	fgInputs.maxLuminance = hdr10 ? dev.GetHDR10PeakNits() : 1.0f;
	m_fsr3FrameGen.SetFrameInputs(fgInputs);
	m_fsr3FrameGenInputsThisFrame = true;
}

// Bloom を合成し、その上へデバッグライン・2D・エフェクトなどの非 Bloom 要素を重ねる。
// ------------------------------------------------------------
// 画面空間ポストパス（RenderGameComposite から呼ばれる）
// ------------------------------------------------------------
namespace
{
	const Camera* ResolveFrameCamera(const Camera* camForFrame)
	{
		return camForFrame ? camForFrame : Camera::GetActiveCamera();
	}

	DirectX::XMFLOAT4X4 StoreTransposed(const DirectX::XMMATRIX& m)
	{
		DirectX::XMFLOAT4X4 out{};
		DirectX::XMStoreFloat4x4(&out, DirectX::XMMatrixTranspose(m));
		return out;
	}

	// 一度だけ警告を出す。flag は呼び出し側で保持する。
	void WarnOnce(bool& flag, const char* category, const char* message)
	{
		if (flag) return;
		flag = true;
		Debug::Logger::Instance().Warn(category, "%s", message);
	}
}

FrameRenderer::PostPassContext FrameRenderer::MakePostPassContext(
	FrameContext& ctx,
	D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
	bool hasDepthSrv,
	bool temporalLightingReset,
	RenderTarget* colorRT,
	Texture* colorTex) const
{
	PostPassContext post{};
	post.cmd = ctx.cmd;
	post.depthSrv = depthSrv;
	post.hasDepthSrv = hasDepthSrv;
	post.temporalLightingReset = temporalLightingReset;
	post.colorRT = colorRT;
	post.colorTex = colorTex;

	const Camera* cam = ResolveFrameCamera(ctx.camForFrame);
	const DirectX::SimpleMath::Matrix view = cam ? cam->GetCameraViewMatrix() : DirectX::SimpleMath::Matrix::Identity;
	const DirectX::SimpleMath::Matrix proj = cam ? cam->GetProjMatrix() : DirectX::SimpleMath::Matrix::Identity;
	const DirectX::SimpleMath::Vector3 camPos = cam ? cam->GetCameraMatrix().Translation() : DirectX::SimpleMath::Vector3::Zero;

	// ジッターなしのカメラ行列（DXR反射・フォグ用）。
	post.cameraInvView = StoreTransposed(DirectX::XMMatrixInverse(nullptr, view));
	post.cameraInvProj = StoreTransposed(DirectX::XMMatrixInverse(nullptr, proj));
	post.cameraViewProj = StoreTransposed(view * proj);
	post.cameraPosition = DirectX::XMFLOAT3(camPos.x, camPos.y, camPos.z);

	// SSGI/GTAOはFSR/TAAと同じジッター付き投影を使う。取得できなかった場合はカメラ投影で代用する。
	post.jitteredProj = ctx.hasGtaoProjectionForFrame ? ctx.gtaoProjectionForFrame : StoreTransposed(proj);
	post.jitteredInvProj = ctx.hasGtaoInvProjectionForFrame ? ctx.gtaoInvProjectionForFrame : post.cameraInvProj;
	return post;
}

void FrameRenderer::SetPostPassOutput(PostPassContext& post, RenderTarget& rt, Texture& tex)
{
	rt.Transition(post.cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	post.colorRT = &rt;
	post.colorTex = &tex;
}

void FrameRenderer::RenderDxrReflectionPass(PostPassContext& post)
{
	m_ssrSettings.enable = false;
	m_ssrSettings.debugMode = 0;
	m_enableSSRTemporal = false;

	auto& s = m_dxrReflectionSettings;
	s.traceMode = 0;
	s.skipSsrWhenDxr = true;
	s.traceResolutionDivisor = std::clamp(s.traceResolutionDivisor, 1, 4);
	s.edgeAwareResolveStrength = std::clamp(s.edgeAwareResolveStrength, 0.0f, 1.0f);
	s.lowResBlurStrength = std::clamp(s.lowResBlurStrength, 0.0f, 1.0f);
	s.lowResBlurRadius = std::clamp(s.lowResBlurRadius, 0.0f, 24.0f);
	s.maxDistance = std::clamp(s.maxDistance, 1.0f, 500.0f);
	s.casterCullDistance = std::clamp(s.casterCullDistance, 1.0f, 500.0f);
	s.casterCullPadding = std::clamp(s.casterCullPadding, 0.0f, 80.0f);
	s.maxDxrInstances = std::clamp(s.maxDxrInstances, 1, 256);
	s.maxSkinnedCasters = std::clamp(s.maxSkinnedCasters, 0, 16);
	s.forceRefreshIntervalFrames = std::clamp(s.forceRefreshIntervalFrames, 0, 600);
	s.skinnedCasterCullDistance = std::clamp(s.skinnedCasterCullDistance, 1.0f, 500.0f);
	s.cpuSkinningThreadThresholdVertices = std::clamp(s.cpuSkinningThreadThresholdVertices, 0, 20000);

	// DXR反射を唯一の反射パスとして実行する（SSRは無効）。
	// DXRが使えない、またはDispatch/合成に失敗した場合は通常のIBL/PBR結果を維持する。
	if (!s.enable || !DxrReflection::InstanceRef().IsReady() || !post.hasDepthSrv)
		return;

	auto* cmd = post.cmd;
	// Inline RayQueryのcompute shaderは、これらのリソースをnon-pixel段階からサンプルする。
	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	m_gbufferNormalRoughnessRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	m_gbufferMaterialRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

	// ジッター付き投影をRayQueryへ渡すと静止した鏡面反射が揺れるため、ジッターなし行列を使う。
	if (DxrReflection::InstanceRef().Dispatch(
		cmd,
		post.depthSrv,
		m_gbufferNormalRoughnessTex.GetSrvGpuHandle(),
		m_gbufferMaterialTex.GetSrvGpuHandle(),
		post.colorTex->GetSrvGpuHandle(),
		post.cameraInvView,
		post.cameraInvProj,
		post.cameraViewProj,
		s))
	{
		m_gbufferNormalRoughnessRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_gbufferMaterialRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_sceneSsrRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		if (DxrReflection::InstanceRef().Composite(
			cmd,
			post.colorTex->GetSrvGpuHandle(),
			m_gbufferMaterialTex.GetSrvGpuHandle(),
			m_gbufferNormalRoughnessTex.GetSrvGpuHandle(),
			m_sceneSsrRT.GetRtv(),
			m_internalWidth,
			m_internalHeight,
			s))
		{
			SetPostPassOutput(post, m_sceneSsrRT, m_sceneSsrTex);
		}
	}

	// Dispatchに失敗した場合でも、後続のPixel Shaderパス用に状態を戻す。
	m_gbufferNormalRoughnessRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_gbufferMaterialRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

bool FrameRenderer::CanRunPostPass(bool enabled, bool ready, bool hasDepthSrv, PassWarnings& warnings, const char* category) const
{
	if (!enabled) return false;
	if (!ready)
	{
		WarnOnce(warnings.notReady, category, "enabled but shader is not ready. Check shader compile path/output window.");
		return false;
	}
	if (!hasDepthSrv)
	{
		WarnOnce(warnings.noDepth, category, "skipped: depth SRV is not available.");
		return false;
	}
	return true;
}

TemporalAccumulationShader::Settings FrameRenderer::MakeLightingTemporalSettings(float historyWeight, float clampMarginLimit) const
{
	TemporalAccumulationShader::Settings t{};
	t.enable = true;
	t.historyWeight = historyWeight;
	t.depthReject = m_temporalDepthReject;
	t.clampStrength = 1.0f;
	t.clampMargin = std::min(m_temporalClampMargin, clampMarginLimit);
	t.motionReject = m_temporalMotionReject;
	t.reactiveFactor = m_temporalReactiveFactor;
	t.debugMode = m_temporalDebugMode;
	return t;
}

void FrameRenderer::RenderSsgiPass(PostPassContext& post)
{
	if (!CanRunPostPass(m_ssgiSettings.enable, m_ssgi.IsReady(), post.hasDepthSrv, m_ssgiWarnings, "SSGI"))
		return;

	auto* cmd = post.cmd;
	SsgiShader::Settings settings = m_ssgiSettings;
	settings.debugMode = m_ssgiDebugMode;

	Texture* sourceTex = post.colorTex;
	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_ssgiRawRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (!m_ssgi.DrawRaw(cmd, sourceTex, post.depthSrv, m_ssgiRawRT.GetRtv(), post.jitteredInvProj, post.jitteredProj,
		m_internalWidth, m_internalHeight, settings,
		m_gbufferNormalRoughnessTex.GetSrvGpuHandle(),
		m_gbufferMaterialTex.GetSrvGpuHandle()))
	{
		WarnOnce(m_ssgiWarnings.drawFailed, "SSGI", "Raw GI failed: scene SRV / depth SRV / RTV / PSO was invalid.");
		return;
	}
	m_ssgiRawRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

	RenderTarget* rawRT = &m_ssgiRawRT;
	Texture* rawTex = &m_ssgiRawTex;
	if (m_enableSSGITemporal && settings.debugMode == 0)
	{
		// Raw GIはシーンカラーよりエネルギーが低いため、最終TAAよりクランプを強めにする。
		const auto temporal = MakeLightingTemporalSettings(m_ssgiTemporalHistoryWeight, 0.035f);
		ApplyTemporalHistoryPass(cmd, "SSGI", rawRT, rawTex, m_ssgiTemporalHistory, temporal, post.depthSrv, post.hasDepthSrv, post.temporalLightingReset);
	}

	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	rawRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_sceneSsgiRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (m_ssgi.DrawComposite(cmd, sourceTex, rawTex, post.depthSrv, m_sceneSsgiRT.GetRtv(), post.jitteredInvProj, post.jitteredProj, m_internalWidth, m_internalHeight, settings))
		SetPostPassOutput(post, m_sceneSsgiRT, m_sceneSsgiTex);
	else
		WarnOnce(m_ssgiWarnings.drawFailed, "SSGI", "Composite failed: scene SRV / raw GI SRV / depth SRV / RTV / PSO was invalid.");
}

void FrameRenderer::RenderGtaoPass(PostPassContext& post)
{
	if (!CanRunPostPass(m_gtaoSettings.enable, m_gtao.IsReady(), post.hasDepthSrv, m_gtaoWarnings, "GTAO"))
		return;

	auto* cmd = post.cmd;
	GtaoShader::Settings settings = m_gtaoSettings;
	settings.debugMode = m_gtaoDebugMode;

	Texture* sourceTex = post.colorTex;
	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_gtaoRawRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (!m_gtao.DrawRaw(cmd, sourceTex, post.depthSrv, m_gtaoRawRT.GetRtv(), post.jitteredInvProj, m_internalWidth, m_internalHeight, settings,
		m_gbufferNormalRoughnessTex.GetSrvGpuHandle(),
		m_gbufferMaterialTex.GetSrvGpuHandle()))
	{
		WarnOnce(m_gtaoWarnings.drawFailed, "GTAO", "Raw AO failed: scene SRV / depth SRV / RTV / PSO was invalid.");
		return;
	}
	m_gtaoRawRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

	RenderTarget* rawRT = &m_gtaoRawRT;
	Texture* rawTex = &m_gtaoRawTex;
	if (m_enableGTAOTemporal && settings.debugMode == 0)
	{
		// AOは0..1なので、強めのクランプでシルエットへのAO引きずりを防ぐ。
		const auto temporal = MakeLightingTemporalSettings(m_gtaoTemporalHistoryWeight, 0.025f);
		ApplyTemporalHistoryPass(cmd, "GTAO", rawRT, rawTex, m_gtaoTemporalHistory, temporal, post.depthSrv, post.hasDepthSrv, post.temporalLightingReset);
	}

	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	rawRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_sceneAoRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (m_gtao.DrawComposite(cmd, sourceTex, rawTex, m_sceneAoRT.GetRtv(), post.jitteredInvProj, m_internalWidth, m_internalHeight, settings))
		SetPostPassOutput(post, m_sceneAoRT, m_sceneAoTex);
	else
		WarnOnce(m_gtaoWarnings.drawFailed, "GTAO", "Composite failed: scene SRV / AO SRV / RTV / PSO was invalid.");
}

void FrameRenderer::RenderVolumetricFogPass(PostPassContext& post)
{
	if (!CanRunPostPass(m_volumetricFogSettings.enable, m_volumetricFog.IsReady(), post.hasDepthSrv, m_fogWarnings, "VolumetricFog"))
		return;

	auto* cmd = post.cmd;
	auto& stdShader = ShaderManager::Instance().Standard();
	const auto& lightData = stdShader.GetLightData();
	DirectX::XMFLOAT3 lightDir = { -0.4f, -0.8f, 0.4f };
	DirectX::XMFLOAT3 lightColor = { 1.0f, 1.0f, 1.0f };
	if (lightData.lightCount > 0)
	{
		const auto& sun = lightData.lights[0];
		lightDir = sun.position;
		lightColor = DirectX::XMFLOAT3(sun.color.x * sun.intensity, sun.color.y * sun.intensity, sun.color.z * sun.intensity);
	}

	VolumetricFogShader::Settings settings = m_volumetricFogSettings;
	settings.debugMode = m_fogDebugMode;
	settings.stepCount = std::clamp(settings.stepCount, 8, 128);

	// 霧を照らす点光源・スポットライト。lights[0] は主平行光、range < 0 は追加平行光なので除く。
	// 霧の届く距離より遠いライトは寄与しないので、カメラに近い順に枠へ入れる。
	std::array<VolumetricFogShader::LocalLight, VolumetricFogShader::kMaxLocalLights> fogLights{};
	int fogLightCount = 0;
	{
		struct Candidate { int index; float distSq; };
		std::array<Candidate, kMaxLights> candidates{};
		int candidateCount = 0;
		const float reach = std::max(settings.maxDistance, 1.0f);
		const int lightCount = std::min(lightData.lightCount, kMaxLights);
		for (int i = 1; i < lightCount; ++i)
		{
			const PointLight& l = lightData.lights[i];
			if (!(l.range > 0.0f) || !(l.intensity > 0.0f)) continue;
			const float dx = l.position.x - post.cameraPosition.x;
			const float dy = l.position.y - post.cameraPosition.y;
			const float dz = l.position.z - post.cameraPosition.z;
			const float distSq = dx * dx + dy * dy + dz * dz;
			const float limit = reach + l.range;
			if (!std::isfinite(distSq) || distSq > limit * limit) continue;
			candidates[static_cast<size_t>(candidateCount++)] = { i, distSq };
		}
		std::sort(candidates.begin(), candidates.begin() + candidateCount,
			[](const Candidate& a, const Candidate& b) { return a.distSq < b.distSq; });
		fogLightCount = std::min(candidateCount, VolumetricFogShader::kMaxLocalLights);
		for (int n = 0; n < fogLightCount; ++n)
		{
			const PointLight& l = lightData.lights[candidates[static_cast<size_t>(n)].index];
			auto& out = fogLights[static_cast<size_t>(n)];
			out.position = l.position;
			out.range = l.range;
			out.radiance = DirectX::XMFLOAT3(l.color.x * l.intensity, l.color.y * l.intensity, l.color.z * l.intensity);
			out.direction = l.direction;
			out.isSpot = (l.lightType == 1) ? 1 : 0;
			out.spotOuterCos = l.spotOuterCos;
			out.spotInnerCos = l.spotInnerCos;
			out.spotFalloff = l.spotFalloff;
		}
	}
	const DirectX::XMFLOAT2 fogWind(lightData.skyCloudMotion.y, lightData.skyCloudMotion.z);

	GpuScopedSection _gpuFog(Dx12Device::Instance().GetGpuProfiler(), cmd, "VolumetricFog");
	// 重いレイマーチはフォグ成分だけを半解像度で計算し、フル解像度のシーンへ深度考慮で合成する。
	const uint32_t fogRenderW = std::max<uint32_t>(1u, (m_internalWidth + 1u) / 2u);
	const uint32_t fogRenderH = std::max<uint32_t>(1u, (m_internalHeight + 1u) / 2u);

	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_sceneFogHalfRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	const bool integrated = m_volumetricFog.DrawIntegrate(
		cmd,
		post.colorTex,
		post.depthSrv,
		stdShader.GetShadowMapSrvGpuHandle(),
		m_sceneFogHalfRT.GetRtv(),
		post.cameraInvProj,
		post.cameraInvView,
		post.cameraPosition,
		lightDir,
		lightColor,
		lightData.ambientColor,
		lightData.lightViewProj,
		lightData.cascadeSplits,
		lightData.shadowMapSize,
		lightData.shadowBias,
		lightData.shadowDistance,
		lightData.cascadeFade,
		m_internalWidth,
		m_internalHeight,
		fogRenderW,
		fogRenderH,
		settings,
		fogLights.data(),
		fogLightCount,
		lightData.skyCloudMotion.x,
		fogWind);
	if (!integrated)
	{
		WarnOnce(m_fogWarnings.drawFailed, "VolumetricFog", "Integrate failed: scene/depth/shadow SRV or output RTV/PSO was invalid.");
		return;
	}

	m_sceneFogHalfRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_sceneFogRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (m_volumetricFog.DrawComposite(cmd, post.colorTex, post.depthSrv, &m_sceneFogHalfTex, m_sceneFogRT.GetRtv(), m_internalWidth, m_internalHeight))
		SetPostPassOutput(post, m_sceneFogRT, m_sceneFogTex);
	else
		WarnOnce(m_fogWarnings.drawFailed, "VolumetricFog", "Composite failed: scene/depth/fog SRV or output RTV/PSO was invalid.");
}

void FrameRenderer::RenderSunGlarePass(PostPassContext& post)
{
	if (!m_sunGlareSettings.enable || !m_volumetricFog.IsSunGlareReady() || !post.hasDepthSrv || !post.colorRT)
		return;

	const auto& lightData = ShaderManager::Instance().Standard().GetLightData();

	// 空に描かれている太陽と同じ向きにする。Skybox_PS は「環境空間」（IBL の Y 回転を掛けた後）で
	// 太陽と比べるので、ワールドで見える太陽はその逆回転の向きにある。
	DirectX::XMFLOAT3 sunDir{ 0.35f, 0.72f, -0.45f };
	float master = 1.0f;
	DirectX::XMFLOAT3 sunColor{ 1.0f, 0.95f, 0.88f };
	const bool timeOfDaySky = lightData.timeOfDayParams.x > 0.001f;
	if (timeOfDaySky)
	{
		const float s = std::sin(lightData.iblRotationY);
		const float c = std::cos(lightData.iblRotationY);
		const auto& e = lightData.skySunDirection;
		sunDir = DirectX::XMFLOAT3(c * e.x - s * e.z, e.y, s * e.x + c * e.z);
		sunColor = DirectX::XMFLOAT3(lightData.skySunColor.x, lightData.skySunColor.y, lightData.skySunColor.z);
		const float night = std::clamp(lightData.timeOfDayParams.w, 0.0f, 1.0f);
		const float space = std::clamp(lightData.skySpaceParams.x, 0.0f, 1.0f);
		const float cloud = std::clamp(lightData.skySunColor.w, 0.0f, 1.0f) * (1.0f - space);
		const float rain = std::clamp(lightData.skyMoonColor.w, 0.0f, 1.0f) * (1.0f - space);
		const float clearAir = std::clamp(1.0f - cloud * 0.80f - rain * 0.95f, 0.0f, 1.0f);
		// 太陽が地平線より下なら出さない（宇宙では地平線が無いので出す）。
		const float aboveHorizon = AppLerp(std::clamp((sunDir.y + 0.02f) / 0.06f, 0.0f, 1.0f), 1.0f, space);
		master = (1.0f - night) * clearAir * aboveHorizon;
	}
	else if (lightData.lightCount > 0 && lightData.lights[0].range < 0.0f)
	{
		const auto& l = lightData.lights[0];
		sunDir = DirectX::XMFLOAT3(-l.position.x, -l.position.y, -l.position.z);
		sunColor = l.color;
	}
	const float len = std::sqrt(sunDir.x * sunDir.x + sunDir.y * sunDir.y + sunDir.z * sunDir.z);
	if (!(len > 1.0e-5f) || master <= 1.0e-4f)
		return;
	sunDir = DirectX::XMFLOAT3(sunDir.x / len, sunDir.y / len, sunDir.z / len);

	post.colorRT->Transition(post.cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
	if (!m_volumetricFog.DrawSunGlare(
		post.cmd,
		post.depthSrv,
		post.colorRT->GetRtv(),
		m_internalWidth,
		m_internalHeight,
		post.cameraViewProj,
		sunDir,
		sunColor,
		master,
		lightData.skyCloudMotion.x,
		m_sunGlareSettings))
	{
		WarnOnce(m_fogWarnings.drawFailed, "SunGlare", "Sun glare draw failed: depth SRV / RTV / PSO was invalid.");
	}
}

void FrameRenderer::RenderPlainFogPass(PostPassContext& post)
{
	const bool enabled = m_plainFogSettings.enable || m_plainFogSettings.pointFogCount > 0;
	if (!enabled || !m_plainFog.IsReady() || !post.hasDepthSrv)
		return;

	auto* cmd = post.cmd;
	post.colorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_scenePlainFogRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (m_plainFog.Draw(cmd, post.colorTex, post.depthSrv, m_scenePlainFogRT.GetRtv(),
		post.cameraInvProj, post.cameraInvView, m_internalWidth, m_internalHeight, m_plainFogSettings))
	{
		SetPostPassOutput(post, m_scenePlainFogRT, m_scenePlainFogTex);
	}
}


void FrameRenderer::RenderBloomAndOverlays(FrameContext& ctx)
{
	auto& cmd = ctx.cmd;

	// ===== 2.5) Bloom合成: 3Dシーンのみ -> PostRT =====
	{
		GpuScopedSection _gpuBloom(Dx12Device::Instance().GetGpuProfiler(), cmd, "BloomComposite");
		Debug::CpuScope _gpuBloomCpu("App/BloomComposite");

		// Bloomはデバッグライン/2Dスプライトより前に適用する。
		// そうしないと明るいUIテクスチャがBloomソースとして抽出され、2D画像の上にグローが乗る。
		m_postRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		ShaderManager::Instance().PostProcess().DrawBrightBloom(&m_gameScreenTex, m_postRT.GetRtv(), m_displayWidth, m_displayHeight);
	}

	// Bloom後に非Bloomオーバーレイを描く。これはシャープなままにし、輝度抽出へ渡さない。
	{
		m_postRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

		// 物理デバッグはFSR/アップスケール後、Bloom後に描く。
		// これによりデバッグラインをBloom抽出とテンポラル履歴に含めない。
		{
			auto& sm = SceneManager::Instance();
			if (!sm.IsSwitching())
			{
				D3D12_CPU_DESCRIPTOR_HANDLE outRtv = m_postRT.GetRtv();
				D3D12_CPU_DESCRIPTOR_HANDLE nullDsv{};
				Physics::PhysicsWorld::Instance().DebugDraw(outRtv, nullDsv);
				Dx12Device::Instance().InvalidateCbvSrvUavHeapCache();
			}
		}

		// ===== FSR3 Frame Generation: HUDless(2D/UIを描く前の最終画像) =====
		// FFXはHUDlessとバックバッファの差分をUIとして切り出し、UIは補間せず最新フレームのまま重ねる。
		// 以前は2D描画後のバックバッファをコピーしていたためHUDless==最終画像となり、UIが無いと判定されて
		// 2D画像/2D UIまで3Dのモーションベクトルで補間され、カメラを動かすと小刻みに揺れていた。
		// Presentと同じトーンマップ/グレーディングで、2Dを描く直前のPostRTを書き出す。
		{
			auto& dev = Dx12Device::Instance();
			const bool editorUiVisible = EditorRuntimeState::IsEditorUiVisible();
			const bool wantHudless =
				m_fsr3FrameGenEnabled && m_fsr3FrameGen.IsReady() && m_fsr3FrameGenInputsThisFrame &&
				dev.IsFrameInterpolationSwapChainEnabled() &&
				(!editorUiVisible || m_fsr3FrameGenAllowWithEditorUi) &&
				m_fsr3HudlessRT.GetResource();
			if (wantHudless)
			{
				GpuScopedSection _gpuHudless(dev.GetGpuProfiler(), cmd, "FSR3_FG_HUDless");
				ApplyColorGradingSettingsToPostProcess();
				m_postRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
				m_fsr3HudlessRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
				ShaderManager::Instance().PostProcess().DrawFinalToRtv(&m_postTex, m_fsr3HudlessRT.GetRtv(), m_displayWidth, m_displayHeight, nullptr);
				m_fsr3HudlessRT.Transition(cmd, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
				m_postRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
			}
		}

		// 2DスプライトはBloom後にPostRTへ描く。
		// UI/2D画像がBright/Bloomソースになるのを防ぐ。
		{
			GpuScopedSection _gpuSprite(Dx12Device::Instance().GetGpuProfiler(), cmd, "Sprite2D");
			Debug::CpuScope _gpuSpriteCpu("App/Sprite2D");

			D3D12_CPU_DESCRIPTOR_HANDLE outRtv = m_postRT.GetRtv();
			cmd->OMSetRenderTargets(1, &outRtv, FALSE, nullptr);

			D3D12_VIEWPORT vp{};
			vp.TopLeftX = 0.0f;
			vp.TopLeftY = 0.0f;
			vp.Width = (float)m_displayWidth;
			vp.Height = (float)m_displayHeight;
			vp.MinDepth = 0.0f;
			vp.MaxDepth = 1.0f;
			cmd->RSSetViewports(1, &vp);

			D3D12_RECT sc{ 0, 0, (LONG)m_displayWidth, (LONG)m_displayHeight };
			cmd->RSSetScissorRects(1, &sc);

			// 2Dパスの途中でオフスクリーンへ寄り道する処理が元のRTVへ戻れるように、
			// 現在の描画先を公開しておく。D3D12にはOMGetRenderTargetsが無い。
			Sprite2DPassTarget::Set(outRtv, m_displayWidth, m_displayHeight);

			// 3Dの光の粒（ScreenParticleRenderer）が壁や床の裏の粒を隠せるよう、このフレームのシーン深度を渡す。
			// HZB / ポスト処理と同じ「読む状態」にするだけなので、深度の中身は変わらない。
			ShaderManager::Instance().ScreenParticles().SetSceneDepth(TransitionSceneDepthForRead(cmd, kSceneDepthReadState));

			ShaderManager::Instance().Sprite2D().Begin();
			// ステージ画像の撮影中は、2D UI（HUD・開始演出のカードなど）を描かない。
			const bool hideUiForCapture = Dx12Device::Instance().IsCaptureHideUi();
			if (!hideUiForCapture && SceneManager::Instance().ShouldDrawMainSceneLayer())
			{
				SceneManager::Instance().DrawSprite();
			}
			// tra_*.json / lod_*.json に置いた2D画像や2D描画ECSはここで描く。
			if (!hideUiForCapture) SceneManager::Instance().DrawTransitionSceneSprite();
			ShaderManager::Instance().Sprite2D().End();

			Sprite2DPassTarget::Clear();
		}

		// エディタビューポート/Present用のSRV。
		m_postRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}
}

// エディタの Game ビューポート用に SDR プレビューを作る。
void FrameRenderer::RenderEditorPreview(FrameContext& ctx)
{
	auto& cmd = ctx.cmd;

	// 共通の最終露出を、エディタSDRプレビューとHDR10/SDR Presentパスの両方で使う。
	ApplyColorGradingSettingsToPostProcess();

	// ===== 3) エディタGameビューポートプレビュー =====
	// F1でエディタUIを隠してゲーム実行している間は、直後のPresentと同じ
	// フルスクリーンTonemapを二重に行わない。UIを戻したフレームから再更新する。
	if (EditorRuntimeState::IsEditorUiVisible())
	{
		GpuScopedSection _gpuEditorPreview(Dx12Device::Instance().GetGpuProfiler(), cmd, "EditorPreviewTonemap");
		Debug::CpuScope _gpuEditorPreviewCpu("App/EditorPreviewTonemap");
		m_gamePreviewRT.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		ShaderManager::Instance().PostProcess().DrawToRtvSDR(&m_postTex, m_gamePreviewRT.GetRtv(), m_displayWidth, m_displayHeight, nullptr);
		m_gamePreviewRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}
}

bool FrameRenderer::CreateInternalDepthTarget(uint32_t width, uint32_t height)
{
	if (width == m_displayWidth && height == m_displayHeight)
	{
		if (m_internalDepthSrvIndex != UINT32_MAX)
		{
			gSrvAllocator.Free(m_internalDepthSrvIndex);
			m_internalDepthSrvIndex = UINT32_MAX;
		}
		m_internalDepth.Reset();
		m_internalDsvHeap.Reset();
		m_internalDepthState = D3D12_RESOURCE_STATE_COMMON;
		return true;
	}

	if (m_internalDepthSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_internalDepthSrvIndex);
		m_internalDepthSrvIndex = UINT32_MAX;
	}
	m_internalDepth.Reset();
	m_internalDsvHeap.Reset();

	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!device) return false;

	D3D12_DESCRIPTOR_HEAP_DESC dsvDesc{};
	dsvDesc.NumDescriptors = 2;
	dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	dsvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	if (FAILED(device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&m_internalDsvHeap))))
		return false;

	D3D12_HEAP_PROPERTIES heapProps{};
	heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
	heapProps.CreationNodeMask = 1;
	heapProps.VisibleNodeMask = 1;

	D3D12_RESOURCE_DESC depthDesc{};
	depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	depthDesc.Width = width;
	depthDesc.Height = height;
	depthDesc.DepthOrArraySize = 1;
	depthDesc.MipLevels = 1;
	depthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
	depthDesc.SampleDesc.Count = 1;
	depthDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
	depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

	D3D12_CLEAR_VALUE clearValue{};
	clearValue.Format = DXGI_FORMAT_D32_FLOAT;
	clearValue.DepthStencil.Depth = 1.0f;
	clearValue.DepthStencil.Stencil = 0;

	if (FAILED(device->CreateCommittedResource(
		&heapProps,
		D3D12_HEAP_FLAG_NONE,
		&depthDesc,
		D3D12_RESOURCE_STATE_DEPTH_WRITE,
		&clearValue,
		IID_PPV_ARGS(&m_internalDepth))))
	{
		return false;
	}
	m_internalDepthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;

	D3D12_DEPTH_STENCIL_VIEW_DESC dsvViewDesc{};
	dsvViewDesc.Format = DXGI_FORMAT_D32_FLOAT;
	dsvViewDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
	dsvViewDesc.Flags = D3D12_DSV_FLAG_NONE;
	const D3D12_CPU_DESCRIPTOR_HANDLE dsv0 = m_internalDsvHeap->GetCPUDescriptorHandleForHeapStart();
	device->CreateDepthStencilView(m_internalDepth.Get(), &dsvViewDesc, dsv0);

	D3D12_DEPTH_STENCIL_VIEW_DESC dsvViewDescRO = dsvViewDesc;
	dsvViewDescRO.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
	D3D12_CPU_DESCRIPTOR_HANDLE dsv1 = dsv0;
	dsv1.ptr += device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
	device->CreateDepthStencilView(m_internalDepth.Get(), &dsvViewDescRO, dsv1);

	m_internalDepthSrvIndex = gSrvAllocator.Allocate();
	if (m_internalDepthSrvIndex == UINT32_MAX)
	{
		return true;
	}

	D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
	srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
	srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MostDetailedMip = 0;
	srvDesc.Texture2D.MipLevels = 1;
	srvDesc.Texture2D.PlaneSlice = 0;
	srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
	device->CreateShaderResourceView(m_internalDepth.Get(), &srvDesc, gSrvAllocator.GetCpuHandle(m_internalDepthSrvIndex));
	return true;
}

void FrameRenderer::ReleaseSizeDependentResources()
{
	Dx12Device::Instance().WaitForGpu();

	if (m_internalDepthSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_internalDepthSrvIndex);
		m_internalDepthSrvIndex = UINT32_MAX;
	}
	m_internalDepth.Reset();
	m_internalDsvHeap.Reset();
	m_internalDepthState = D3D12_RESOURCE_STATE_COMMON;

	m_sceneSsrTex.Term();
	m_sceneSsrRT.Term();
	DxrReflection::InstanceRef().Term();
	m_gtaoRawTex.Term();
	m_gtaoRawRT.Term();
	m_sceneAoTex.Term();
	m_sceneAoRT.Term();
	m_ssgiRawTex.Term();
	m_ssgiRawRT.Term();
	m_sceneSsgiTex.Term();
	m_sceneSsgiRT.Term();
	m_sceneIndicatorTex.Term();
	m_sceneIndicatorRT.Term();
	m_scenePlainFogTex.Term();
	m_scenePlainFogRT.Term();
	m_sceneFogHalfTex.Term();
	m_sceneFogHalfRT.Term();
	m_sceneFogTex.Term();
	m_sceneFogRT.Term();
	m_gbufferPbrExtraTex.Term();
	m_gbufferPbrExtraRT.Term();
	m_gbufferAlbedoTex.Term();
	m_gbufferAlbedoRT.Term();
	m_gbufferEmissiveTex.Term();
	m_gbufferEmissiveRT.Term();
	m_gbufferMaterialTex.Term();
	m_gbufferMaterialRT.Term();
	m_gbufferNormalRoughnessTex.Term();
	m_gbufferNormalRoughnessRT.Term();
	m_sceneTex.Term();
	m_sceneRT.Term();
	m_postTex.Term();
	m_postRT.Term();
	m_gamePreviewTex.Term();
	m_gamePreviewRT.Term();
	m_gameScreenTex.Term();
	m_gameScreenRT.Term();
	m_motionVectorsTex.Term();
	m_motionVectorsRT.Term();
	m_ssrTemporalHistory.Term();
	m_ssgiTemporalHistory.Term();
	m_gtaoTemporalHistory.Term();
	m_taaTemporalHistory.Term();
	m_temporalDepthHistoryTex.Term();
	m_temporalDepthHistoryRT.Term();
	// SwapChain に登録した補間コールバックを外してから、補間入力（HUDless / Upscaler 共有リソース）を捨てる。
	m_fsr3FrameGen.Term();
	m_fsr3HudlessRT.Term();
	m_fsr3OpaqueColorRT.Term();
	m_fsr3ReactiveRT.Term();
	m_fsr3.Term();
	EffekseerManagerDX12::Instance().Term();
}

bool FrameRenderer::RecreateSizeDependentResources(uint32_t width, uint32_t height)
{
	if (width == 0 || height == 0)
		return false;

	ReleaseSizeDependentResources();

	m_displayWidth = width;
	m_displayHeight = height;
	ComputeInternalResolution();
	Debug::Logger::Instance().Info("Window", "Recreate render targets: internal=%ux%u output=%ux%u fullscreen=%d",
		m_internalWidth, m_internalHeight, m_displayWidth, m_displayHeight, m_displayFullScreen ? 1 : 0);

	if (!CreateSizeDependentTargets()) return false;

	InitFsr3Upscaler(false);
	m_fsr3LoggedConfig = false;
	m_fsr3LoggedFirstDispatch = false;
	RecreateFsr3FrameGeneration();

	if (m_editorHooks.setGameViewTexture)
	{
		m_editorHooks.setGameViewTexture(&m_gamePreviewTex, m_displayWidth, m_displayHeight);
	}

	EffekseerManagerDX12::Instance().Init(
		static_cast<int>(m_internalWidth),
		static_cast<int>(m_internalHeight),
		kSceneColorFormat,
		DXGI_FORMAT_D32_FLOAT);

	InvalidateTemporalHistories();
	m_hasPrevViewProj = false;
	m_prevActiveCamera = nullptr;
	m_jitterIndex = 0;
	m_currJitterPixels = { 0.0f, 0.0f };
	m_prevJitterPixels = { 0.0f, 0.0f };
	return true;
}

void FrameRenderer::ComputeInternalResolution()
{
	m_internalWidth = (std::max)(1u, static_cast<uint32_t>(std::lround(static_cast<double>(m_displayWidth) * static_cast<double>(m_renderScale))));
	// 高さは幅から求め、アスペクト比を正確に維持する。
	m_internalHeight = (std::max)(1u, static_cast<uint32_t>(std::lround(
		static_cast<double>(m_internalWidth) * static_cast<double>(m_displayHeight) / static_cast<double>(m_displayWidth))));
}

bool FrameRenderer::CreateTargetWithSrv(RenderTarget& rt, Texture& tex, uint32_t width, uint32_t height, DXGI_FORMAT format, bool allowUav)
{
	return rt.Init(width, height, format, allowUav) &&
		tex.CreateFromRenderTarget(Dx12Device::Instance().GetDevice(), rt.GetResource(), rt.GetFormat());
}

bool FrameRenderer::InitTemporalHistoryTarget(TemporalHistoryTarget& history, const char* label)
{
	history.Term();
	for (int i = 0; i < RenderConfig::kTemporalHistoryBufferCount; ++i)
	{
		if (!history.rt[i].Init(m_internalWidth, m_internalHeight, kSceneColorFormat))
		{
			Debug::Logger::Instance().Warn("Temporal", "%s history RT init failed", label);
			return false;
		}
		if (!history.tex[i].CreateFromRenderTarget(Dx12Device::Instance().GetDevice(), history.rt[i].GetResource(), history.rt[i].GetFormat()))
		{
			Debug::Logger::Instance().Warn("Temporal", "%s history SRV init failed", label);
			return false;
		}
	}
	history.valid = false;
	history.index = 0;
	return true;
}

// 解像度に依存するレンダーターゲットを、現在の内部解像度 / 出力解像度で作る。起動時とリサイズ時の共通処理。
bool FrameRenderer::CreateSizeDependentTargets()
{
	if (!Dx12Device::Instance().GetDevice()) return false;
	const uint32_t w = m_internalWidth;
	const uint32_t h = m_internalHeight;

	// 内部解像度とウィンドウ解像度が異なる場合は、内部深度（DSV + SRV）を作る。
	// renderScale < 1.0 のときに Depth / Color / MotionVectors の解像度を一致させるため。
	if (!CreateInternalDepthTarget(w, h)) return false;
	// 内部HDRレンダーターゲット。スワップチェイン/バックバッファはLDRのままにし、最後のPresentパスでだけトーンマップする。
	if (!CreateTargetWithSrv(m_sceneRT, m_sceneTex, w, h, kSceneColorFormat)) return false;

	// Deferred/ポストエフェクト用GBuffer。
	if (!CreateTargetWithSrv(m_gbufferNormalRoughnessRT, m_gbufferNormalRoughnessTex, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
	if (!CreateTargetWithSrv(m_gbufferMaterialRT, m_gbufferMaterialTex, w, h, DXGI_FORMAT_R8G8B8A8_UNORM)) return false;
	if (!CreateTargetWithSrv(m_gbufferEmissiveRT, m_gbufferEmissiveTex, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
	if (!CreateTargetWithSrv(m_gbufferAlbedoRT, m_gbufferAlbedoTex, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
	if (!CreateTargetWithSrv(m_gbufferPbrExtraRT, m_gbufferPbrExtraTex, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;

	// 画面空間エフェクトの出力。直前のシーンカラーをSRVで読みながら書くため、パスごとに別RTを持つ。
	// SSR合成出力。SSGI/GTAO/Fog/TAAではこれを新しいシーンカラーとして読む。
	if (!CreateTargetWithSrv(m_sceneSsrRT, m_sceneSsrTex, w, h, kSceneColorFormat)) return false;
	// DXR反射出力。DXR/DXCが使えない場合はSSR/IBLフォールバックを維持する。
	DxrReflection::InstanceRef().Init(w, h, kSceneColorFormat);
	// GTAO / SSGI は Raw を分けて保持し、テンポラル蓄積がシーンカラー全体ではなく AO / GI 成分だけに効くようにする。
	if (!CreateTargetWithSrv(m_gtaoRawRT, m_gtaoRawTex, w, h, kSceneColorFormat)) return false;
	if (!CreateTargetWithSrv(m_sceneAoRT, m_sceneAoTex, w, h, kSceneColorFormat)) return false;
	if (!CreateTargetWithSrv(m_ssgiRawRT, m_ssgiRawTex, w, h, kSceneColorFormat)) return false;
	if (!CreateTargetWithSrv(m_sceneSsgiRT, m_sceneSsgiTex, w, h, kSceneColorFormat)) return false;
	// Volumetric Fog は半解像度で計算してから合成する。
	if (!CreateTargetWithSrv(m_sceneFogRT, m_sceneFogTex, w, h, kSceneColorFormat)) return false;
	const uint32_t fogHalfW = std::max<uint32_t>(1u, (w + 1u) / 2u);
	const uint32_t fogHalfH = std::max<uint32_t>(1u, (h + 1u) / 2u);
	if (!CreateTargetWithSrv(m_sceneFogHalfRT, m_sceneFogHalfTex, fogHalfW, fogHalfH, kSceneColorFormat)) return false;
	// 普通の距離霧は VolumetricFog とは別RTにして、両方ONでも読み書き競合しないようにする。
	if (!CreateTargetWithSrv(m_scenePlainFogRT, m_scenePlainFogTex, w, h, kSceneColorFormat)) return false;
	// 地面投影インジケーター（視界コーン / 攻撃予告）。
	if (!CreateTargetWithSrv(m_sceneIndicatorRT, m_sceneIndicatorTex, w, h, kSceneColorFormat)) return false;

	// テンポラルアップスケーラ用MotionVectors RT。FSR3/TAA/テンポラルデノイズ向けで、内部解像度。
	if (!CreateTargetWithSrv(m_motionVectorsRT, m_motionVectorsTex, w, h, DXGI_FORMAT_R16G16_FLOAT)) return false;
	if (!InitTemporalHistoryTarget(m_ssrTemporalHistory, "SSR")) return false;
	if (!InitTemporalHistoryTarget(m_ssgiTemporalHistory, "SSGI")) return false;
	if (!InitTemporalHistoryTarget(m_gtaoTemporalHistory, "GTAO")) return false;
	if (!InitTemporalHistoryTarget(m_taaTemporalHistory, "TAA")) return false;
	if (!CreateTargetWithSrv(m_temporalDepthHistoryRT, m_temporalDepthHistoryTex, w, h, DXGI_FORMAT_R32_FLOAT)) return false;
	m_temporalDepthHistoryValid = false;

	// GameScreen RT。フル解像度で、エディタのGameビューポートに使う。
	// FSR/アップスケール、デバッグライン、スプライト、ブルームで明るい値が潰れないようHDRのまま保持する (FSR3 の出力先なので UAV も許可)。
	if (!CreateTargetWithSrv(m_gameScreenRT, m_gameScreenTex, m_displayWidth, m_displayHeight, kSceneColorFormat, true)) return false;
	// ポストプロセスRT。ブルーム適用後の結果を保持する。GameScreenRTをサンプルしながら合成結果を書けるよう分ける。
	// PostRTもHDR。PostProcessShader::Draw()でのみLDRへ変換する。
	if (!CreateTargetWithSrv(m_postRT, m_postTex, m_displayWidth, m_displayHeight, kSceneColorFormat)) return false;
	// エディタGameビューポート用プレビュー。ImGuiはHDRトーンマップなしで直接表示するため、ここはLDRで保持する。
	if (!CreateTargetWithSrv(m_gamePreviewRT, m_gamePreviewTex, m_displayWidth, m_displayHeight, DXGI_FORMAT_R8G8B8A8_UNORM)) return false;
	return true;
}

// 解像度に依存しない画面空間エフェクトのシェーダーを作る。失敗したエフェクトだけを無効にして起動は続ける。
void FrameRenderer::InitPostEffectShaders()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();
	if (!m_gtao.Init(device))
	{
		m_gtaoSettings.enable = false;
		Debug::Logger::Instance().Warn("GTAO", "GTAO disabled (shader init failed)");
	}
	if (!m_ssgi.Init(device))
	{
		m_ssgiSettings.enable = false;
		Debug::Logger::Instance().Warn("SSGI", "SSGI disabled (shader init failed)");
	}
	if (!m_volumetricFog.Init(device))
	{
		m_volumetricFogSettings.enable = false;
		Debug::Logger::Instance().Warn("VolumetricFog", "Volumetric fog disabled (shader init failed)");
	}
	if (!m_plainFog.Init(device))
	{
		m_plainFogSettings.enable = false;
		Debug::Logger::Instance().Warn("PlainFog", "Plain distance fog disabled (shader init failed)");
	}
	if (!m_groundIndicator.Init(device))
	{
		m_groundIndicatorEnabled = false;
		Debug::Logger::Instance().Warn("GroundIndicator", "Ground indicator pass disabled (shader init failed)");
	}
	// ゲームプレイ用の日向判定。
	if (!m_shadowQuery.Init(device))
	{
		m_shadowQueryEnabled = false;
		Debug::Logger::Instance().Warn("ShadowQuery",
			"Shadow query pass disabled (%s). Gameplay sun/shade checks fall back to physics rays.",
			m_shadowQuery.GetLastError());
	}
	if (!m_temporalAccumulation.Init(device))
	{
		m_enableTAA = false;
		m_enableSSRTemporal = false;
		m_enableSSGITemporal = false;
		m_enableGTAOTemporal = false;
		Debug::Logger::Instance().Warn("Temporal", "Temporal accumulation disabled (shader init failed)");
	}
}

// FSR3 Upscaler を出力解像度で初期化する。失敗してもアップスケールなしで実行できる (SDKのlib/header不足対策)。
void FrameRenderer::InitFsr3Upscaler(bool startup)
{
	if (!m_useFSR3)
	{
		m_fsr3.Term();
		Debug::Logger::Instance().Info("FSR3", startup
			? "FSR3 startup init skipped because release-editor safe mode keeps FSR3 off."
			: "FSR3 resize init skipped because release-editor safe mode keeps FSR3 off.");
		return;
	}
	if (!m_fsr3.Init(Dx12Device::Instance().GetDevice(), m_displayWidth, m_displayHeight))
	{
		m_useFSR3 = false;
		Debug::Logger::Instance().Warn("FSR3", startup ? "FSR3 disabled (Init failed)" : "FSR3 disabled after resize (Init failed)");
		return;
	}
	if (!startup) return;

	Debug::Logger::Instance().Info("FSR3", "FSR3 ready=%d", m_fsr3.IsReady() ? 1 : 0);
	// internal == output の場合はアップスケーラDispatchを省略する。
	if (m_internalWidth == m_displayWidth && m_internalHeight == m_displayHeight)
	{
		Debug::Logger::Instance().Warn(
			"FSR3",
			"FSR3 is initialized. Upscaler dispatch is skipped when internal==output. Use m_renderScale < 1.0f to upscale.");
	}
}

bool FrameRenderer::EnsureFsr3ReactiveTargets()
{
	auto matches = [&](const RenderTarget& rt, DXGI_FORMAT format)
		{
			ID3D12Resource* res = rt.GetResource();
			if (!res || rt.GetFormat() != format) return false;
			const D3D12_RESOURCE_DESC desc = res->GetDesc();
			return desc.Width == m_internalWidth && desc.Height == m_internalHeight;
		};

	const DXGI_FORMAT sceneFormat = m_sceneRT.GetFormat();
	if (!matches(m_fsr3OpaqueColorRT, sceneFormat))
	{
		m_fsr3OpaqueColorRT.Term();
		if (!m_fsr3OpaqueColorRT.Init(m_internalWidth, m_internalHeight, sceneFormat)) return false;
	}
	if (!matches(m_fsr3ReactiveRT, DXGI_FORMAT_R8_UNORM))
	{
		m_fsr3ReactiveRT.Term();
		if (!m_fsr3ReactiveRT.Init(m_internalWidth, m_internalHeight, DXGI_FORMAT_R8_UNORM, true)) return false;
	}
	return true;
}

void FrameRenderer::InvalidateTemporalHistories()
{
	m_ssrTemporalHistory.valid = false;
	m_ssgiTemporalHistory.valid = false;
	m_gtaoTemporalHistory.valid = false;
	m_taaTemporalHistory.valid = false;
	m_temporalDepthHistoryValid = false;
	m_fsrResetHistoryThisFrame = true;
}

bool FrameRenderer::ApplyTemporalHistoryPass(
	ID3D12GraphicsCommandList* cmd,
	const char* passName,
	RenderTarget*& sceneColorRT,
	Texture*& sceneColorTex,
	FrameRenderer::TemporalHistoryTarget& history,
	const TemporalAccumulationShader::Settings& settings,
	D3D12_GPU_DESCRIPTOR_HANDLE currentDepthSrv,
	bool hasDepthSrv,
	bool forceReset)
{
	if (!settings.enable) return false;
	if (!cmd || !sceneColorRT || !sceneColorTex) return false;
	if (!m_temporalAccumulation.IsReady()) return false;
	if (!hasDepthSrv || currentDepthSrv.ptr == 0) return false;
	if (m_motionVectorsTex.GetSrvGpuHandle().ptr == 0) return false;
	if (m_temporalDepthHistoryTex.GetSrvGpuHandle().ptr == 0) return false;

	const uint32_t readIndex = history.index & 1u;
	const uint32_t writeIndex = 1u - readIndex;
	const bool reset = forceReset || !history.valid || !m_temporalDepthHistoryValid;

	sceneColorRT->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	history.rt[readIndex].Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_temporalDepthHistoryRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_motionVectorsRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	history.rt[writeIndex].Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);

	if (!m_temporalAccumulation.Draw(
		cmd,
		sceneColorTex,
		&history.tex[readIndex],
		currentDepthSrv,
		&m_temporalDepthHistoryTex,
		&m_motionVectorsTex,
		history.rt[writeIndex].GetRtv(),
		m_internalWidth,
		m_internalHeight,
		settings,
		reset))
	{
		return false;
	}

	history.rt[writeIndex].Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	history.index = writeIndex;
	history.valid = true;
	sceneColorRT = &history.rt[writeIndex];
	sceneColorTex = &history.tex[writeIndex];

	static bool s_loggedSsr = false;
	static bool s_loggedSsgi = false;
	static bool s_loggedGtao = false;
	static bool s_loggedTaa = false;
	bool* logged = nullptr;
	if (passName && strcmp(passName, "SSR") == 0) logged = &s_loggedSsr;
	else if (passName && strcmp(passName, "SSGI") == 0) logged = &s_loggedSsgi;
	else if (passName && strcmp(passName, "GTAO") == 0) logged = &s_loggedGtao;
	else if (passName && strcmp(passName, "TAA") == 0) logged = &s_loggedTaa;
	if (logged && !*logged)
	{
		*logged = true;
		Debug::Logger::Instance().Info("Temporal", "%s temporal accumulation enabled. historyWeight=%.2f depthReject=%.4f", passName, settings.historyWeight, settings.depthReject);
	}

	return true;
}

void FrameRenderer::RecreateFsr3FrameGeneration()
{
	ID3D12Device* device = Dx12Device::Instance().GetDevice();

	m_fsr3FrameGen.Term();
	m_fsr3HudlessRT.Term();
	m_fsr3FrameGenInitFailed = false;
	m_fsr3FrameGenInputsThisFrame = false;
	m_fsr3FrameGenActiveThisFrame = false;
	m_fsr3FrameGenLastError.clear();

	// Frame Generation の入力は Upscaler が Dispatch のたびに書き出す共有リソース。
	// Upscaler が使えない構成、または SwapChain が補間用に差し替わっていない構成では作らない。
	if (!device || !m_fsr3FrameGenEnabled || !m_useFSR3 || !m_fsr3.IsReady() || m_displayWidth == 0 || m_displayHeight == 0 ||
		!Dx12Device::Instance().IsFrameInterpolationSwapChainEnabled())
		return;

	const DXGI_FORMAT backBufferFormat = Dx12Device::Instance().GetBackBufferFormat();

	// HUDless はバックバッファのコピー先なので、バックバッファと同じ形式・サイズで持つ。
	if (!m_fsr3HudlessRT.Init(m_displayWidth, m_displayHeight, backBufferFormat))
	{
		m_fsr3HudlessRT.Term();
		m_fsr3FrameGenInitFailed = true;
		m_fsr3FrameGenLastError = "HUDless render target creation failed";
		Debug::Logger::Instance().Warn("FSR3FG", "HUDless render target creation failed. Frame Generation disabled.");
		return;
	}

	if (!m_fsr3FrameGen.Init(device, m_displayWidth, m_displayHeight, backBufferFormat))
	{
		m_fsr3FrameGenLastError = m_fsr3FrameGen.GetLastError();
		m_fsr3FrameGenInitFailed = true;
		m_fsr3HudlessRT.Term();
		m_fsr3FrameGen.Term();
		Debug::Logger::Instance().Warn("FSR3FG", "Frame Generation init failed: %s", m_fsr3FrameGenLastError.c_str());
		return;
	}

	Debug::Logger::Instance().Info("FSR3FG", "Frame Generation ready (%ux%u)", m_displayWidth, m_displayHeight);
}

void FrameRenderer::SetDisplayMode(uint32_t width, uint32_t height, bool fullScreen)
{
	m_displayWidth = width;
	m_displayHeight = height;
	m_displayFullScreen = fullScreen;
}

void FrameRenderer::SetSSGIEnabled(bool enabled)
{
	m_ssgiSettings.enable = enabled;
}

void FrameRenderer::SetGTAOEnabled(bool enabled)
{
	m_gtaoSettings.enable = enabled;
}

void FrameRenderer::SetVolumetricFogEnabled(bool enabled)
{
	m_volumetricFogSettings.enable = enabled;
}

void FrameRenderer::SetPlainFogEnabled(bool enabled)
{
	m_plainFogSettings.enable = enabled;
}

void FrameRenderer::SetSSREnabled(bool /*enabled*/)
{
	// DXR単独の反射確認パス。現状SSRは意図的に無効化する。
	m_ssrSettings.enable = false;
	m_enableSSRTemporal = false;
}

void FrameRenderer::SetFSR3Enabled(bool enabled)
{
	m_useFSR3 = enabled;
	m_fsrResetHistoryThisFrame = true;
}

void FrameRenderer::SetSSGIIntensity(float intensity)
{
	m_ssgiSettings.intensity = std::clamp(intensity, 0.0f, 1.60f);
}

void FrameRenderer::SetGTAOStrength(float strength)
{
	m_gtaoSettings.strength = std::clamp(strength, 0.0f, 8.0f);
}

void FrameRenderer::SetVolumetricFogDensity(float density)
{
	m_volumetricFogSettings.density = std::clamp(density, 0.0f, 0.20f);
}

void FrameRenderer::SetPlainFogDensity(float density)
{
	m_plainFogSettings.density = std::clamp(density, 0.0f, 1.0f);
}

void FrameRenderer::SetFSR3Sharpness(float sharpness, bool enableOverride)
{
	m_fsrSharpnessOverrideEnable = enableOverride;
	m_fsrSharpnessOverride = std::clamp(sharpness, 0.0f, 1.0f);
	m_fsrResetHistoryThisFrame = true;
}

void FrameRenderer::ApplyRuntimePlainFogSettingRequests()
{
	RuntimePlainFogSettings::Settings request{};
	if (!RuntimePlainFogSettings::ConsumeDirty(request))
	{
		return;
	}

	request = RuntimePlainFogSettings::Sanitize(request);
	m_plainFogSettings.enable = request.enable;
	m_plainFogSettings.density = request.density;
	m_plainFogSettings.startDistance = request.startDistance;
	m_plainFogSettings.endDistance = request.endDistance;
	m_plainFogSettings.maxOpacity = request.maxOpacity;
	m_plainFogSettings.skyFogAmount = request.skyFogAmount;
	m_plainFogSettings.heightFogEnabled = request.heightFogEnabled;
	m_plainFogSettings.baseHeight = request.baseHeight;
	m_plainFogSettings.heightFalloff = request.heightFalloff;
	m_plainFogSettings.heightStrength = request.heightStrength;
	m_plainFogSettings.color = request.color;
	m_plainFogSettings.pointFogCount = std::min<uint32_t>(request.pointFogCount, RuntimePlainFogSettings::kMaxPointFogs);
	for (uint32_t i = 0; i < m_plainFogSettings.pointFogCount; ++i)
	{
		m_plainFogSettings.pointFogs[i] = RuntimePlainFogSettings::SanitizePointFog(request.pointFogs[i]);
	}
	for (uint32_t i = m_plainFogSettings.pointFogCount; i < RuntimePlainFogSettings::kMaxPointFogs; ++i)
	{
		m_plainFogSettings.pointFogs[i] = RuntimePlainFogSettings::PointFog{};
	}
}

void FrameRenderer::ApplyRenderTechnologyCleanPreset()
{
	m_ssgiSettings.enable = true;
	m_ssgiSettings.radius = 1.02f;
	m_ssgiSettings.intensity = 0.36f;
	m_ssgiSettings.saturation = 0.90f;
	m_ssgiSettings.maxBounce = 1.95f;
	m_ssgiSettings.thickness = 0.92f;
	m_ssgiSettings.normalBias = 0.05f;
	m_ssgiSettings.minRadiusPx = 1.0f;
	m_ssgiSettings.maxRadiusPx = 50.0f;
	m_ssgiSettings.fadeDistance = 110.0f;
	m_ssgiSettings.directionCount = 8;
	m_ssgiSettings.stepCount = 4;
	m_ssgiDebugMode = 0;

	m_gtaoSettings.enable = true;
	m_gtaoSettings.radius = 0.92f;
	m_gtaoSettings.strength = 1.55f;
	m_gtaoSettings.power = 1.04f;
	m_gtaoSettings.bias = 0.030f;
	m_gtaoSettings.thickness = 0.48f;
	m_gtaoSettings.directionCount = 4;
	m_gtaoSettings.stepCount = 2;
	m_gtaoDebugMode = 0;

	m_ssrSettings.enable = false;
	m_ssrSettings.strength = 0.40f;
	m_ssrSettings.maxDistance = 58.0f;
	m_ssrSettings.thickness = 0.28f;
	m_ssrSettings.normalBias = 0.060f;
	m_ssrSettings.stepCount = 72;
	m_ssrSettings.binarySearchSteps = 4;
	m_ssrSettings.roughnessFadeStart = 0.18f;
	m_ssrSettings.roughnessFadeEnd = 0.62f;
	m_ssrSettings.edgeFade = 0.145f;
	m_ssrSettings.debugMode = 0;
	m_enableSSRTemporal = false;
	m_ssrTemporalHistoryWeight = 0.46f;

	m_volumetricFogSettings.enable = true;
	m_volumetricFogSettings.density = 0.0105f;
	m_volumetricFogSettings.heightFalloff = 0.035f;
	m_volumetricFogSettings.startDistance = 6.0f;
	m_volumetricFogSettings.maxDistance = 190.0f;
	m_volumetricFogSettings.lightIntensity = 1.18f;
	m_volumetricFogSettings.ambientIntensity = 0.052f;
	m_volumetricFogSettings.anisotropy = 0.72f;
	m_volumetricFogSettings.lightShaftStrength = 1.78f;
	m_volumetricFogSettings.lightShaftFocus = 26.0f;
	m_volumetricFogSettings.skyFogAmount = 0.055f;
	m_volumetricFogSettings.shadowStrength = 0.98f;
	m_volumetricFogSettings.shadowSoftness = 0.78f;
	m_volumetricFogSettings.stepCount = 72;
	m_volumetricFogSettings.renderScale = 0.5f;
	m_fogDebugMode = 0;

	m_shadowStrength = 0.72f;
	m_shadowSoftness = 1.35f;
	m_shadowBias = 0.00045f;
	m_shadowBiasWorldLimit = 0.030f;
	m_shadowDistance = 300.0f;
	m_shadowCascadeLambda = 0.70f;
	m_shadowCascadeFade = 12.0f;
	m_shadowNormalOffset = 0.38f;
	m_shadowPcfRadius = 1.20f;
	m_shadowContactHardening = 0.35f;
	m_environment.m_pbrIblDiffuseStrength = 0.64f;
	m_environment.m_pbrIblSpecularStrength = 0.42f;
	m_environment.m_pbrEnvironmentExposure = 0.86f;
	m_environment.m_pbrSkyboxIntensity = 0.72f;
	m_environment.m_pbrEnvGroundColor = DirectX::XMFLOAT3(0.055f, 0.060f, 0.065f);
	m_environment.m_pbrEnvHorizonColor = DirectX::XMFLOAT3(0.54f, 0.66f, 0.78f);
	m_environment.m_pbrEnvZenithColor = DirectX::XMFLOAT3(0.16f, 0.31f, 0.56f);

	// 起動直後から50～60fpsの揺れを起こしにくいDXR設定にする。
	// 低解像度トレース + ブラー + キャスター上限で、反射の存在感を残しながらスパイクを抑える。
	m_dxrReflectionSettings.enable = true;
	m_dxrReflectionSettings.maxDistance = 90.0f;
	m_dxrReflectionSettings.casterCullDistance = 105.0f;
	m_dxrReflectionSettings.casterCullPadding = 10.0f;
	m_dxrReflectionSettings.enableInstanceBudget = true;
	m_dxrReflectionSettings.maxDxrInstances = 24;
	m_dxrReflectionSettings.enableSkinnedCasterLimit = true;
	m_dxrReflectionSettings.maxSkinnedCasters = 0;
	m_dxrReflectionSettings.skinnedCasterCullDistance = 50.0f;
	m_dxrReflectionSettings.traceResolutionDivisor = 4;
	m_dxrReflectionSettings.checkerboardTrace = false;
	m_dxrReflectionSettings.edgeAwareResolve = false;
	m_dxrReflectionSettings.fastMaterialOnlyHits = true;
	m_dxrReflectionSettings.resolveMaterialOnlyColorFromScene = false;
	m_dxrReflectionSettings.blurLowResReflection = true;
	m_dxrReflectionSettings.lowResBlurStrength = 1.0f;
	m_dxrReflectionSettings.lowResBlurRadius = 14.0f;
	m_dxrReflectionSettings.preferFastDxrBuild = true;
	m_dxrReflectionSettings.reuseStaticReflection = true;
	m_dxrReflectionSettings.updateOnlyWhenNeeded = true;
	m_dxrReflectionSettings.allowDynamicReceiverReuse = true;
	m_dxrReflectionSettings.forceRefreshIntervalFrames = 0;
	m_dxrReflectionSettings.enableCpuSkinningMultithread = true;

	m_fsrSharpnessOverrideEnable = true;
	m_fsrSharpnessOverride = 0.18f;
	m_enableTAA = true;
	m_enableSSGITemporal = true;
	m_enableGTAOTemporal = true;
	m_taaHistoryWeight = 0.78f;
	m_ssgiTemporalHistoryWeight = 0.82f;
	m_gtaoTemporalHistoryWeight = 0.66f;
	m_temporalDepthReject = 0.0035f;
	m_temporalClampMargin = 0.070f;
	m_temporalMotionReject = 96.0f;
	m_temporalReactiveFactor = 0.20f;
	ClampRenderTechnologySettings();
	m_fsrResetHistoryThisFrame = true;
}

void FrameRenderer::ApplyRenderTechnologyStrongCheckPreset()
{
	m_ssgiSettings.enable = true;
	m_ssgiSettings.radius = 1.16f;
	m_ssgiSettings.intensity = 0.52f;
	m_ssgiSettings.saturation = 1.15f;
	m_ssgiSettings.maxBounce = 2.35f;
	m_ssgiSettings.thickness = 1.12f;
	m_ssgiSettings.normalBias = 0.04f;
	m_ssgiSettings.minRadiusPx = 1.0f;
	m_ssgiSettings.maxRadiusPx = 60.0f;
	m_ssgiSettings.fadeDistance = 135.0f;
	m_ssgiSettings.directionCount = 12;
	m_ssgiSettings.stepCount = 6;
	m_ssgiDebugMode = 0;

	m_gtaoSettings.enable = true;
	m_gtaoSettings.radius = 1.15f;
	m_gtaoSettings.strength = 2.15f;
	m_gtaoSettings.power = 1.20f;
	m_gtaoSettings.bias = 0.030f;
	m_gtaoSettings.thickness = 0.62f;
	m_gtaoSettings.directionCount = 6;
	m_gtaoSettings.stepCount = 4;
	m_gtaoDebugMode = 0;

	m_ssrSettings.enable = false;
	m_ssrSettings.strength = 0.56f;
	m_ssrSettings.maxDistance = 72.0f;
	m_ssrSettings.thickness = 0.34f;
	m_ssrSettings.normalBias = 0.070f;
	m_ssrSettings.stepCount = 88;
	m_ssrSettings.binarySearchSteps = 4;
	m_ssrSettings.roughnessFadeStart = 0.20f;
	m_ssrSettings.roughnessFadeEnd = 0.68f;
	m_ssrSettings.edgeFade = 0.160f;
	m_ssrSettings.debugMode = 0;
	m_enableSSRTemporal = false;
	m_ssrTemporalHistoryWeight = 0.52f;

	m_shadowStrength = 0.90f;
	m_shadowSoftness = 1.05f;
	m_shadowBias = 0.00035f;
	m_shadowBiasWorldLimit = 0.030f;
	m_shadowDistance = 300.0f;
	m_shadowCascadeLambda = 0.78f;
	m_shadowCascadeFade = 12.0f;
	m_shadowNormalOffset = 0.32f;
	m_shadowPcfRadius = 0.95f;
	m_shadowContactHardening = 0.15f;
	m_environment.m_pbrIblDiffuseStrength = 0.74f;
	m_environment.m_pbrIblSpecularStrength = 0.52f;
	m_environment.m_pbrEnvironmentExposure = 0.95f;
	m_environment.m_pbrSkyboxIntensity = 0.78f;
	m_environment.m_pbrEnvGroundColor = DirectX::XMFLOAT3(0.060f, 0.064f, 0.070f);
	m_environment.m_pbrEnvHorizonColor = DirectX::XMFLOAT3(0.60f, 0.72f, 0.86f);
	m_environment.m_pbrEnvZenithColor = DirectX::XMFLOAT3(0.18f, 0.34f, 0.62f);

	m_fsrSharpnessOverrideEnable = true;
	m_fsrSharpnessOverride = 0.22f;
	m_enableTAA = true;
	m_enableSSGITemporal = true;
	m_enableGTAOTemporal = true;
	m_taaHistoryWeight = 0.80f;
	m_ssgiTemporalHistoryWeight = 0.86f;
	m_gtaoTemporalHistoryWeight = 0.68f;
	m_temporalDepthReject = 0.0045f;
	m_temporalClampMargin = 0.085f;
	m_temporalMotionReject = 112.0f;
	m_temporalReactiveFactor = 0.18f;
	ClampRenderTechnologySettings();
	m_fsrResetHistoryThisFrame = true;
}

namespace
{
	// 画質プリセットごとの値。Low/Medium は SSGI・ボリュームフォグ・DXR反射を切り、それらの細かい値は触らない。
	struct RenderQualityPresetValues
	{
		struct Gtao { int directionCount; int stepCount; float strength; float radius; };
		struct Ssgi { int directionCount; int stepCount; float intensity; float radius; float saturation; };
		struct Fog { int stepCount; float density; float maxDistance; float lightShaftStrength; float shadowStrength; float shadowSoftness; };
		struct Dxr { int maxDxrInstances; int maxSkinnedCasters; float lowResBlurRadius; };

		Gtao gtao;
		bool highEnd;
		Ssgi ssgi;
		Fog fog;
		Dxr dxr;
		float fsrSharpness;
		float renderScale;
	};

	const RenderQualityPresetValues* FindRenderQualityPresetValues(RenderQualityPreset preset)
	{
		static const RenderQualityPresetValues kLow{ { 2, 1, 1.15f, 0.80f }, false, {}, {}, {}, 0.30f, 0.67f };
		static const RenderQualityPresetValues kMedium{ { 4, 2, 1.35f, 0.90f }, false, {}, {}, {}, 0.24f, 0.75f };
		static const RenderQualityPresetValues kHigh{
			{ 4, 2, 1.55f, 0.95f }, true,
			{ 4, 2, 0.34f, 0.96f, 0.88f },
			{ 64, 0.0100f, 180.0f, 1.72f, 0.96f, 0.82f },
			{ 24, 0, 14.0f },
			0.20f, 0.75f };
		static const RenderQualityPresetValues kUltra{
			{ 6, 3, 1.75f, 1.05f }, true,
			{ 8, 4, 0.42f, 1.05f, 1.0f },
			{ 72, 0.0105f, 190.0f, 1.78f, 0.98f, 0.78f },
			{ 40, 1, 12.0f },
			0.10f, 1.0f };
		switch (preset)
		{
		case RenderQualityPreset::Low: return &kLow;
		case RenderQualityPreset::Medium: return &kMedium;
		case RenderQualityPreset::High: return &kHigh;
		case RenderQualityPreset::Ultra: return &kUltra;
		default: return nullptr;
		}
	}
}

void FrameRenderer::ApplyRenderQualityPreset(RenderQualityPreset preset)
{
#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	// Release x64 は Debug と同じ直接実行の安定性を優先する。
	// UIや保存設定からHigh/Ultraが戻っても、起動直後に重い描画経路へ戻さない。
	if (preset != RenderQualityPreset::Custom)
	{
		m_renderQualityPreset = RenderQualityPreset::Custom;
		m_ssgiDebugMode = 0;
		m_gtaoDebugMode = 0;
		m_fogDebugMode = 0;
		m_ssrSettings.enable = false;
		m_ssrSettings.debugMode = 0;
		m_enableTAA = false;
		m_enableSSRTemporal = false;
		m_enableSSGITemporal = false;
		m_enableGTAOTemporal = false;
		m_useFSR3 = false;
		m_enableObjectMotionVectors = true;
		m_autoSkipObjectMotionVectorsWhenStatic = true;
		m_ssgiSettings.enable = false;
		m_gtaoSettings.enable = false;
		m_volumetricFogSettings.enable = false;
		m_dxrReflectionSettings.enable = false;
		m_preferHDR10Output = false;
		m_renderScale = 1.0f;
		ClampRenderTechnologySettings();
		InvalidateTemporalHistories();
		m_fsrResetHistoryThisFrame = true;
		return;
	}
#endif
	m_renderQualityPreset = preset;
	if (preset == RenderQualityPreset::Custom)
	{
		// Custom は「今の手動設定を維持する」ための状態。
		// Combo で Custom を選んだだけで描画設定を戻さない。
		return;
	}

	// 共通: 手動検証向けの極端なデバッグ表示はプリセット適用時に戻す。
	m_ssgiDebugMode = 0;
	m_gtaoDebugMode = 0;
	m_fogDebugMode = 0;
	m_ssrSettings.enable = false;
	m_ssrSettings.debugMode = 0;
	m_enableSSRTemporal = false;
	m_enableObjectMotionVectors = true;
	m_autoSkipObjectMotionVectorsWhenStatic = true;
	m_fsrSharpnessOverrideEnable = true;
	m_enableTAA = true;
	m_useFSR3 = m_fsr3.IsReady();

	const RenderQualityPresetValues* values = FindRenderQualityPresetValues(preset);
	if (!values)
	{
		m_renderQualityPreset = RenderQualityPreset::Custom;
	}
	else
	{
		m_gtaoSettings.enable = true;
		m_gtaoSettings.directionCount = values->gtao.directionCount;
		m_gtaoSettings.stepCount = values->gtao.stepCount;
		m_gtaoSettings.strength = values->gtao.strength;
		m_gtaoSettings.radius = values->gtao.radius;
		m_enableGTAOTemporal = true;

		m_ssgiSettings.enable = values->highEnd;
		m_enableSSGITemporal = values->highEnd;
		m_volumetricFogSettings.enable = values->highEnd;
		m_volumetricFogSettings.renderScale = 0.5f;
		m_dxrReflectionSettings.enable = values->highEnd;
		if (!values->highEnd)
		{
			m_volumetricFogSettings.stepCount = 10;
		}
		else
		{
			m_ssgiSettings.directionCount = values->ssgi.directionCount;
			m_ssgiSettings.stepCount = values->ssgi.stepCount;
			m_ssgiSettings.intensity = values->ssgi.intensity;
			m_ssgiSettings.radius = values->ssgi.radius;
			m_ssgiSettings.saturation = values->ssgi.saturation;

			m_volumetricFogSettings.stepCount = values->fog.stepCount;
			m_volumetricFogSettings.density = values->fog.density;
			m_volumetricFogSettings.maxDistance = values->fog.maxDistance;
			m_volumetricFogSettings.lightShaftStrength = values->fog.lightShaftStrength;
			m_volumetricFogSettings.lightShaftFocus = 26.0f;
			m_volumetricFogSettings.skyFogAmount = 0.055f;
			m_volumetricFogSettings.shadowStrength = values->fog.shadowStrength;
			m_volumetricFogSettings.shadowSoftness = values->fog.shadowSoftness;

			// 反射は1/4解像度で、変化した時だけ更新する。
			m_dxrReflectionSettings.traceResolutionDivisor = 4;
			m_dxrReflectionSettings.enableInstanceBudget = true;
			m_dxrReflectionSettings.maxDxrInstances = values->dxr.maxDxrInstances;
			m_dxrReflectionSettings.enableSkinnedCasterLimit = true;
			m_dxrReflectionSettings.maxSkinnedCasters = values->dxr.maxSkinnedCasters;
			m_dxrReflectionSettings.preferFastDxrBuild = true;
			m_dxrReflectionSettings.reuseStaticReflection = true;
			m_dxrReflectionSettings.updateOnlyWhenNeeded = true;
			m_dxrReflectionSettings.allowDynamicReceiverReuse = true;
			m_dxrReflectionSettings.forceRefreshIntervalFrames = 0;
			m_dxrReflectionSettings.blurLowResReflection = true;
			m_dxrReflectionSettings.lowResBlurStrength = 1.0f;
			m_dxrReflectionSettings.lowResBlurRadius = values->dxr.lowResBlurRadius;
		}
		m_fsrSharpnessOverride = values->fsrSharpness;
		SetRenderScaleAndRecreate(values->renderScale);
	}

	ClampRenderTechnologySettings();
	InvalidateTemporalHistories();
	m_fsrResetHistoryThisFrame = true;
}

void FrameRenderer::SetRenderScaleAndRecreate(float scale)
{
	scale = std::clamp(scale, 0.50f, 1.0f);
	if (std::fabs(m_renderScale - scale) < 0.001f)
	{
		return;
	}

	m_renderScale = scale;
	InvalidateTemporalHistories();
	m_fsrResetHistoryThisFrame = true;
	// 内部解像度の RT 作り直しは、Application が毎フレームの安全な境界で
	// ConsumeRenderScaleRecreateRequest() を見て行う。
	// ここで RuntimeDisplaySettings::RequestWindowSize(今の大きさ) を出してはいけない。
	// 要求は 1 枠しかないので、同じフレームに設定画面から出た「新しい解像度」の要求を
	// 古い大きさで上書きしてしまい、解像度の変更が反映されなくなる。
	m_pendingRenderScaleRecreate = true;
}

void FrameRenderer::ClampRenderTechnologySettings()
{
	m_ssgiSettings.radius = std::clamp(m_ssgiSettings.radius, 0.05f, 3.0f);
	m_ssgiSettings.intensity = std::clamp(m_ssgiSettings.intensity, 0.0f, 1.60f);
	m_ssgiSettings.saturation = std::clamp(m_ssgiSettings.saturation, 0.0f, 1.80f);
	m_ssgiSettings.maxBounce = std::clamp(m_ssgiSettings.maxBounce, 0.25f, 4.50f);
	m_ssgiSettings.thickness = std::clamp(m_ssgiSettings.thickness, 0.05f, 2.0f);
	m_ssgiSettings.normalBias = std::clamp(m_ssgiSettings.normalBias, 0.0f, 0.45f);
	m_ssgiSettings.minRadiusPx = std::clamp(m_ssgiSettings.minRadiusPx, 0.5f, 16.0f);
	m_ssgiSettings.maxRadiusPx = std::clamp(m_ssgiSettings.maxRadiusPx, m_ssgiSettings.minRadiusPx + 1.0f, 128.0f);
	m_ssgiSettings.fadeDistance = std::clamp(m_ssgiSettings.fadeDistance, 5.0f, 250.0f);
	m_ssgiSettings.directionCount = std::clamp(m_ssgiSettings.directionCount, 4, 12);
	m_ssgiSettings.stepCount = std::clamp(m_ssgiSettings.stepCount, 2, 8);
	m_ssgiDebugMode = std::clamp(m_ssgiDebugMode, 0, 3);

	m_gtaoSettings.radius = std::clamp(m_gtaoSettings.radius, 0.05f, 3.0f);
	m_gtaoSettings.strength = std::clamp(m_gtaoSettings.strength, 0.0f, 6.0f);
	m_gtaoSettings.power = std::clamp(m_gtaoSettings.power, 0.25f, 3.0f);
	m_gtaoSettings.bias = std::clamp(m_gtaoSettings.bias, 0.0f, 0.30f);
	m_gtaoSettings.thickness = std::clamp(m_gtaoSettings.thickness, 0.05f, 1.50f);
	m_gtaoSettings.directionCount = std::clamp(m_gtaoSettings.directionCount, 2, 8);
	m_gtaoSettings.stepCount = std::clamp(m_gtaoSettings.stepCount, 1, 4);
	m_gtaoDebugMode = std::clamp(m_gtaoDebugMode, 0, 2);

	m_ssrSettings.strength = std::clamp(m_ssrSettings.strength, 0.0f, 2.0f);
	m_ssrSettings.maxDistance = std::clamp(m_ssrSettings.maxDistance, 1.0f, 240.0f);
	m_ssrSettings.thickness = std::clamp(m_ssrSettings.thickness, 0.005f, 3.0f);
	m_ssrSettings.normalBias = std::clamp(m_ssrSettings.normalBias, 0.0f, 0.80f);
	m_ssrSettings.stepCount = std::clamp(m_ssrSettings.stepCount, 8, 128);
	m_ssrSettings.binarySearchSteps = std::clamp(m_ssrSettings.binarySearchSteps, 0, 6);
	m_ssrSettings.roughnessFadeStart = std::clamp(m_ssrSettings.roughnessFadeStart, 0.0f, 0.98f);
	m_ssrSettings.roughnessFadeEnd = std::clamp(m_ssrSettings.roughnessFadeEnd, m_ssrSettings.roughnessFadeStart + 0.01f, 1.0f);
	m_ssrSettings.edgeFade = std::clamp(m_ssrSettings.edgeFade, 0.001f, 0.35f);
	m_ssrSettings.debugMode = std::clamp(m_ssrSettings.debugMode, 0, 3);

	m_volumetricFogSettings.density = std::clamp(m_volumetricFogSettings.density, 0.0f, 0.20f);
	m_volumetricFogSettings.heightFalloff = std::clamp(m_volumetricFogSettings.heightFalloff, 0.0f, 2.0f);
	m_volumetricFogSettings.startDistance = std::clamp(m_volumetricFogSettings.startDistance, 0.0f, 500.0f);
	m_volumetricFogSettings.maxDistance = std::clamp(m_volumetricFogSettings.maxDistance, 1.0f, 1000.0f);
	m_volumetricFogSettings.lightIntensity = std::clamp(m_volumetricFogSettings.lightIntensity, 0.0f, 5.0f);
	m_volumetricFogSettings.ambientIntensity = std::clamp(m_volumetricFogSettings.ambientIntensity, 0.0f, 3.0f);
	m_volumetricFogSettings.anisotropy = std::clamp(m_volumetricFogSettings.anisotropy, -0.90f, 0.90f);
	m_volumetricFogSettings.lightShaftStrength = std::clamp(m_volumetricFogSettings.lightShaftStrength, 0.0f, 4.0f);
	m_volumetricFogSettings.lightShaftFocus = std::clamp(m_volumetricFogSettings.lightShaftFocus, 1.0f, 80.0f);
	m_volumetricFogSettings.skyFogAmount = std::clamp(m_volumetricFogSettings.skyFogAmount, 0.0f, 1.0f);
	m_volumetricFogSettings.shadowStrength = std::clamp(m_volumetricFogSettings.shadowStrength, 0.0f, 2.0f);
	m_volumetricFogSettings.shadowSoftness = std::clamp(m_volumetricFogSettings.shadowSoftness, 0.1f, 4.0f);
	m_volumetricFogSettings.stepCount = std::clamp(m_volumetricFogSettings.stepCount, 8, 128);
	m_volumetricFogSettings.renderScale = 0.5f;
	m_fogDebugMode = std::clamp(m_fogDebugMode, 0, 2);

	m_plainFogSettings.density = std::clamp(m_plainFogSettings.density, 0.0f, 1.0f);
	m_plainFogSettings.startDistance = std::clamp(m_plainFogSettings.startDistance, 0.0f, 100000.0f);
	m_plainFogSettings.endDistance = std::clamp(m_plainFogSettings.endDistance, m_plainFogSettings.startDistance + 0.01f, 100000.0f);
	m_plainFogSettings.maxOpacity = std::clamp(m_plainFogSettings.maxOpacity, 0.0f, 1.0f);
	m_plainFogSettings.skyFogAmount = std::clamp(m_plainFogSettings.skyFogAmount, 0.0f, 1.0f);
	m_plainFogSettings.heightFalloff = std::clamp(m_plainFogSettings.heightFalloff, 0.0f, 10.0f);
	m_plainFogSettings.heightStrength = std::clamp(m_plainFogSettings.heightStrength, 0.0f, 1.0f);
	m_plainFogSettings.color.x = std::clamp(m_plainFogSettings.color.x, 0.0f, 1.0f);
	m_plainFogSettings.color.y = std::clamp(m_plainFogSettings.color.y, 0.0f, 1.0f);
	m_plainFogSettings.color.z = std::clamp(m_plainFogSettings.color.z, 0.0f, 1.0f);

	m_dxrReflectionSettings.traceResolutionDivisor = std::clamp(m_dxrReflectionSettings.traceResolutionDivisor, 1, 4);
	m_dxrReflectionSettings.maxDxrInstances = std::clamp(m_dxrReflectionSettings.maxDxrInstances, 1, 256);
	m_dxrReflectionSettings.maxSkinnedCasters = std::clamp(m_dxrReflectionSettings.maxSkinnedCasters, 0, 16);
	m_dxrReflectionSettings.forceRefreshIntervalFrames = std::clamp(m_dxrReflectionSettings.forceRefreshIntervalFrames, 0, 600);

	m_shadowStrength = std::clamp(m_shadowStrength, 0.0f, 2.0f);
	m_shadowSoftness = std::clamp(m_shadowSoftness, 0.25f, 5.0f);
	m_shadowBias = std::clamp(m_shadowBias, 0.0f, 0.0025f);
	m_shadowDistance = std::clamp(m_shadowDistance, 10.0f, 1000.0f);
	m_shadowCascadeLambda = std::clamp(m_shadowCascadeLambda, 0.0f, 1.0f);
	m_shadowCascadeFade = std::clamp(m_shadowCascadeFade, 0.0f, 40.0f);
	m_shadowNormalOffset = std::clamp(m_shadowNormalOffset, 0.0f, 3.0f);
	m_shadowBiasWorldLimit = std::clamp(m_shadowBiasWorldLimit, 0.0005f, 0.50f);
	m_shadowPcfRadius = std::clamp(m_shadowPcfRadius, 0.25f, 5.0f);
	m_shadowContactHardening = std::clamp(m_shadowContactHardening, 0.0f, 2.0f);
	m_environment.m_pbrIblDiffuseStrength = std::clamp(m_environment.m_pbrIblDiffuseStrength, 0.0f, 2.2f);
	m_environment.m_pbrIblSpecularStrength = std::clamp(m_environment.m_pbrIblSpecularStrength, 0.0f, 1.5f);
	m_environment.m_pbrEnvironmentExposure = std::clamp(m_environment.m_pbrEnvironmentExposure, 0.0f, 3.0f);
	m_environment.m_pbrSkyboxIntensity = std::clamp(m_environment.m_pbrSkyboxIntensity, 0.0f, 2.0f);
	m_environment.m_timeOfDayHour = std::clamp(m_environment.m_timeOfDayHour, 0.0f, RenderConfig::kHoursPerDay);
	m_environment.m_timeOfDayAutoHoursPerSecond = std::clamp(m_environment.m_timeOfDayAutoHoursPerSecond, 0.0f, RenderConfig::kHoursPerDay);
	m_environment.m_timeOfDayLatitudeDegrees = std::clamp(m_environment.m_timeOfDayLatitudeDegrees, -RenderConfig::kLatitudeLimitDegrees, RenderConfig::kLatitudeLimitDegrees);
	m_environment.m_timeOfDayDayOfYear = std::clamp(m_environment.m_timeOfDayDayOfYear, RenderConfig::kMinDayOfYear, RenderConfig::kMaxDayOfYear);
	m_environment.m_timeOfDayAzimuthDegrees = std::clamp(m_environment.m_timeOfDayAzimuthDegrees, -RenderConfig::kAzimuthLimitDegrees, RenderConfig::kAzimuthLimitDegrees);
	m_environment.m_timeOfDaySkyBlend = std::clamp(m_environment.m_timeOfDaySkyBlend, 0.0f, 1.0f);
	m_environment.m_timeOfDayHdriOverlayBlend = std::clamp(m_environment.m_timeOfDayHdriOverlayBlend, 0.0f, 1.0f);
	m_environment.m_weatherState = std::clamp(m_environment.m_weatherState, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
	m_environment.m_weatherBlend = std::clamp(m_environment.m_weatherBlend, 0.0f, 1.0f);

	m_taaHistoryWeight = std::clamp(m_taaHistoryWeight, 0.0f, 0.95f);
	m_ssrTemporalHistoryWeight = std::clamp(m_ssrTemporalHistoryWeight, 0.0f, 0.75f);
	m_ssgiTemporalHistoryWeight = std::clamp(m_ssgiTemporalHistoryWeight, 0.0f, 0.95f);
	m_gtaoTemporalHistoryWeight = std::clamp(m_gtaoTemporalHistoryWeight, 0.0f, 0.92f);
	m_temporalDepthReject = std::clamp(m_temporalDepthReject, 0.0001f, 0.0500f);
	m_temporalClampMargin = std::clamp(m_temporalClampMargin, 0.0f, 0.50f);
	m_temporalMotionReject = std::clamp(m_temporalMotionReject, 8.0f, 512.0f);
	m_temporalReactiveFactor = std::clamp(m_temporalReactiveFactor, 0.0f, 1.0f);
	m_temporalDebugMode = std::clamp(m_temporalDebugMode, 0, 3);

	m_fsrSharpnessOverride = std::clamp(m_fsrSharpnessOverride, 0.0f, 1.0f);
	m_finalExposure = std::clamp(m_finalExposure, 0.0f, 2.0f);
	m_colorGradeContrast = std::clamp(m_colorGradeContrast, 0.0f, 2.0f);
	m_colorGradeSaturation = std::clamp(m_colorGradeSaturation, 0.0f, 2.0f);
	m_colorGradeTemperature = std::clamp(m_colorGradeTemperature, -1.0f, 1.0f);
	m_colorGradeTint = std::clamp(m_colorGradeTint, -1.0f, 1.0f);
	m_colorGradeShadowLift = std::clamp(m_colorGradeShadowLift, 0.0f, 0.25f);
	m_colorGradeShadowThreshold = std::clamp(m_colorGradeShadowThreshold, 0.02f, 1.0f);
	m_colorGradeLift.x = std::clamp(m_colorGradeLift.x, -0.25f, 0.25f);
	m_colorGradeLift.y = std::clamp(m_colorGradeLift.y, -0.25f, 0.25f);
	m_colorGradeLift.z = std::clamp(m_colorGradeLift.z, -0.25f, 0.25f);
	m_colorGradeGamma.x = std::clamp(m_colorGradeGamma.x, 0.20f, 3.0f);
	m_colorGradeGamma.y = std::clamp(m_colorGradeGamma.y, 0.20f, 3.0f);
	m_colorGradeGamma.z = std::clamp(m_colorGradeGamma.z, 0.20f, 3.0f);
	m_colorGradeGain.x = std::clamp(m_colorGradeGain.x, 0.0f, 3.0f);
	m_colorGradeGain.y = std::clamp(m_colorGradeGain.y, 0.0f, 3.0f);
	m_colorGradeGain.z = std::clamp(m_colorGradeGain.z, 0.0f, 3.0f);
	m_colorGradeLutIntensity = std::clamp(m_colorGradeLutIntensity, 0.0f, 1.0f);
}

// 時刻 (太陽高度) に応じて、影の強さ・柔らかさ・PCF半径・接地影の強さを調整する。
// High Contrast Shadow Look では、正午は黒く・日没前は強く硬く・夜の段階の開始とともに消す。
void FrameRenderer::ApplyTimeOfDayToShadowParams(const ShadowNightSync& night, bool highContrastShadowLook,
	float& shadowStrength, float& shadowSoftness, float& shadowPcfRadius, float& contactShadowStrength) const
{
	// 白夜のステージでは光と影の濃さを固定時刻の値にする（EnvironmentController と同じ時刻）。
	const AppSolarPosition solarPosition = AppCalculatePhysicalSunPosition(
		m_environment.GetLightingLookHour(),
		m_environment.m_timeOfDayLatitudeDegrees,
		m_environment.m_timeOfDayDayOfYear,
		m_environment.m_timeOfDayAzimuthDegrees,
		m_environment.m_timeOfDayFlipEastWest,
		m_environment.m_timeOfDayFlipNorthSouth,
		m_environment.m_timeOfDayInvertY,
		m_environment.m_timeOfDayMidnightSun,
		m_environment.m_timeOfDayMidnightSunElevationDegrees);
	const float sunHeight = solarPosition.sunHeight;
	const float dayFactor = AppSmoothStep(-0.06f, 0.28f, sunHeight);
	const float nightFactor = AppSmoothStep(-0.04f, -0.34f, sunHeight);
	const float horizonFactor = 1.0f - AppSmoothStep(0.16f, 0.55f, std::fabs(sunHeight));
	const float twilightFactor = horizonFactor * (1.0f - nightFactor * 0.35f);
	const float sunsetFactor = AppSaturate(twilightFactor * AppSmoothStep(-0.20f, 0.12f, sunHeight));

	if (!highContrastShadowLook)
	{
		// Low-angle sun looks better with stronger, less blurred silhouettes.
		// This is applied only around dawn/dusk so daytime shadows stay natural.
		shadowStrength = AppLerp(shadowStrength, std::min(1.60f, shadowStrength * 1.38f + 0.12f), sunsetFactor);
		shadowSoftness = AppLerp(shadowSoftness, std::max(0.42f, shadowSoftness * 0.56f), sunsetFactor);
		shadowSoftness = AppLerp(1.10f, shadowSoftness, dayFactor);
		shadowPcfRadius = AppLerp(shadowPcfRadius, std::max(0.52f, shadowPcfRadius * 0.66f), sunsetFactor);
		contactShadowStrength = AppLerp(contactShadowStrength, std::min(1.56f, contactShadowStrength * 1.16f + 0.06f), sunsetFactor);
		return;
	}

	const float noonShadowFactor = AppSmoothStep(0.28f, 0.72f, sunHeight) * (1.0f - sunsetFactor) * (1.0f - nightFactor);
	// 太陽が低い間は影を強く、硬く維持する。以前はdayFactorが落ちるほど
	// softnessを1.08へ戻していたため、日没前から影がぼやけていた。
	// sunsetFactorが日没直前に下がっても、nightFactorが危険開始へ届くまでは
	// 強調を引き継ぐ。これで太陽が完全に沈むまで影が薄くならない。
	const float fadeStartSunHeight = night.transition ? night.fadeStartSunHeight : 0.0f;
	const float beforeFadeHold = AppSaturate((fadeStartSunHeight + 0.18f - solarPosition.sceneToSun.y) / 0.18f);
	const float highContrastShadowHold = (std::max)(sunsetFactor, beforeFadeHold);
	// 緩和開始を固定nightFactorではなく、公開された夜の段階と共通化する。
	// 同じvisibilityを実シャドウ強度へ掛けるため、消失開始とDamage開始が一致する。
	const float shadowActionNightRelease = night.transition
		? (night.nightPhaseActive ? (1.0f - night.shadowVisibility) : 0.0f)
		: AppSmoothStep(0.62f, 0.92f, nightFactor);

	// 正午は実シャドウを十分黒くするが、PCFを潰すほど硬くしない。
	// 黒さと内部の読みやすさは最終シェーダーで別々に制御する。
	const float noonStrengthTarget = std::clamp(shadowStrength * 1.10f + 0.04f, 0.96f, 1.08f);
	const float noonSoftnessTarget = std::clamp(shadowSoftness * 0.78f, 0.68f, 0.82f);
	shadowStrength = AppLerp(shadowStrength, noonStrengthTarget, noonShadowFactor);
	shadowSoftness = AppLerp(shadowSoftness, noonSoftnessTarget, noonShadowFactor);
	shadowStrength = AppLerp(shadowStrength, std::min(1.68f, shadowStrength * 1.46f + 0.16f), highContrastShadowHold);
	shadowSoftness = AppLerp(shadowSoftness, std::max(0.40f, shadowSoftness * 0.52f), highContrastShadowHold);
	shadowStrength = AppLerp(shadowStrength, 0.0f, shadowActionNightRelease);
	shadowSoftness = AppLerp(shadowSoftness, std::max(0.96f, shadowSoftness * 1.22f), shadowActionNightRelease);

	// 半影を消し切らず、接地部分だけを少し強める。これにより影は黒くても
	// 輪郭がギザギザ・二重線にならず、足元や遮蔽物との関係を読み取れる。
	const float noonPcfTarget = std::clamp(shadowPcfRadius * 0.80f, 0.72f, 0.90f);
	const float noonContactTarget = std::clamp(contactShadowStrength * 1.10f + 0.05f, 1.05f, 1.35f);
	shadowPcfRadius = AppLerp(shadowPcfRadius, noonPcfTarget, noonShadowFactor);
	contactShadowStrength = AppLerp(contactShadowStrength, noonContactTarget, noonShadowFactor);
	shadowPcfRadius = AppLerp(shadowPcfRadius, std::max(0.48f, shadowPcfRadius * 0.60f), highContrastShadowHold);
	contactShadowStrength = AppLerp(contactShadowStrength, std::min(1.58f, contactShadowStrength * 1.18f + 0.07f), highContrastShadowHold);
	// 接地影も同じvisibilityで消す。地形の接地影だけ残って安全地帯に見える状態を防ぐ。
	shadowPcfRadius = AppLerp(shadowPcfRadius, std::max(0.98f, shadowPcfRadius * 1.24f), shadowActionNightRelease);
	contactShadowStrength = AppLerp(contactShadowStrength, 0.0f, shadowActionNightRelease);
}

// 宇宙背景。空だけを差し替えると、明るい青空の環境光のままシーンが浮いて見える。
// 環境光とフォグも同じ量だけ宇宙の色へ寄せて、背景と地面を馴染ませる。
void FrameRenderer::ApplySpaceSkyAndEnvironmentLight()
{
	auto& stdShader = ShaderManager::Instance().Standard();
	const float spaceAmount = m_environment.m_spaceSkyEnabled ? std::clamp(m_environment.m_spaceSkyAmount, 0.0f, 1.0f) : 0.0f;
	stdShader.SetSpaceSky(
		spaceAmount,
		m_environment.m_spaceSkyNebulaStrength,
		m_environment.m_spaceSkyStarDensity,
		m_environment.m_spaceSkyHorizonGlow,
		m_environment.m_spaceSkyNebulaColorA,
		m_environment.m_spaceSkyNebulaColorB,
		m_environment.m_spaceSkyDeepColor);

	DirectX::XMFLOAT3 envGround = m_environment.m_pbrEnvGroundColor;
	DirectX::XMFLOAT3 envHorizon = m_environment.m_pbrEnvHorizonColor;
	DirectX::XMFLOAT3 envZenith = m_environment.m_pbrEnvZenithColor;
	if (spaceAmount > 0.0005f)
	{
		const float tint = spaceAmount * std::clamp(m_environment.m_spaceSkyAmbientTint, 0.0f, 1.0f);
		// 星雲の色をそのまま環境光にすると彩度が高すぎるので、深宇宙の色へ寄せてから混ぜる。
		const DirectX::XMFLOAT3 spaceGround(
			m_environment.m_spaceSkyDeepColor.x * 1.6f + 0.010f,
			m_environment.m_spaceSkyDeepColor.y * 1.6f + 0.011f,
			m_environment.m_spaceSkyDeepColor.z * 1.6f + 0.018f);
		const DirectX::XMFLOAT3 spaceHorizon = AppLerp3(DirectX::XMFLOAT3(0.045f, 0.055f, 0.095f), m_environment.m_spaceSkyNebulaColorB, 0.30f);
		const DirectX::XMFLOAT3 spaceZenith = AppLerp3(DirectX::XMFLOAT3(0.030f, 0.036f, 0.080f), m_environment.m_spaceSkyNebulaColorA, 0.26f);
		envGround = AppLerp3(envGround, spaceGround, tint);
		envHorizon = AppLerp3(envHorizon, spaceHorizon, tint);
		envZenith = AppLerp3(envZenith, spaceZenith, tint);

		if (m_environment.m_timeOfDayAffectsFog)
		{
			m_volumetricFogSettings.albedo = AppLerp3(
				m_volumetricFogSettings.albedo,
				AppLerp3(DirectX::XMFLOAT3(0.34f, 0.38f, 0.58f), m_environment.m_spaceSkyNebulaColorB, 0.35f),
				tint);
			// 宇宙の空でも、浮いたステージのまわりには霧の層を残す（以前は 0.45 倍・空は 0.35 倍でほぼ見えなかった）。
			m_volumetricFogSettings.density *= AppLerp(1.0f, 0.85f, tint);
			m_volumetricFogSettings.skyFogAmount *= AppLerp(1.0f, 0.70f, tint);
		}
	}

	stdShader.SetPbrIblStrength(m_environment.m_pbrIblDiffuseStrength, m_environment.m_pbrIblSpecularStrength, m_environment.m_pbrEnvironmentExposure);
	stdShader.SetPbrEnvironmentColors(envGround, envHorizon, envZenith);
	stdShader.SetSkyboxIntensity(m_environment.m_pbrSkyboxIntensity);
	stdShader.SetIblRotationY(DirectX::XMConvertToRadians(m_environment.m_pbrIblRotationYDegrees));
	stdShader.SetSkyboxEnabled(m_environment.m_pbrSkyboxEnabled);
}

void FrameRenderer::ApplyShadowSettingsToStandardShader(bool refreshTimeOfDay)
{
	const bool highContrastShadowLook = (m_environment.m_environmentLookPreset == 2);
	// ゲーム側が同じフレームに公開した夜の影フェード (High Contrast Shadow Look の時だけ使う)。
	ShadowNightSync night{};
	night.transition = highContrastShadowLook && GamePauseState::HasNightShadowTransition();
	if (night.transition)
	{
		night.fadeStartSunHeight = GamePauseState::GetNightShadowFadeStartSunHeight();
		night.nightPhaseActive = GamePauseState::IsNightShadowPhaseActive();
		night.shadowVisibility = GamePauseState::GetNightShadowVisibility();
	}
	if (refreshTimeOfDay) m_environment.ApplyTimeOfDayToLighting();
	auto& stdShader = ShaderManager::Instance().Standard();

	// ApplyTimeOfDayToLightingはScene更新前にも呼ばれる。Play中はここで
	// ゲーム側が同じフレームに公開したvisibilityだけを上書きし、
	// 雲時間やHDRI遷移を二重に進めず描画とDamageを同期する。
	const float shadowProfileNow = AppSaturate((std::clamp(m_environment.m_environmentShadowContrast, 0.55f, 1.75f) - 0.55f) / 1.20f);
	const float twilightProfileNow = AppSaturate((std::clamp(m_environment.m_environmentTwilightContrast, 0.60f, 1.60f) - 0.60f) / 1.00f);
	const float readabilityBaseNow = highContrastShadowLook
		? std::clamp(AppLerp(0.08f, 0.96f, shadowProfileNow) * AppLerp(0.78f, 1.04f, twilightProfileNow), 0.0f, 1.10f)
		: 0.0f;
	stdShader.SetEnvironmentShadowReadability(readabilityBaseNow * (night.nightPhaseActive ? night.shadowVisibility : 1.0f));
	stdShader.SetEnvironmentShadowOutline(m_shadowOutlineEnabled ? m_shadowOutlineStrength : 0.0f, m_shadowOutlineWidth, m_shadowOutlineDarkness);

	float shadowStrength = m_shadowStrength;
	float shadowSoftness = m_shadowSoftness;
	float shadowPcfRadius = m_shadowPcfRadius;
	float contactShadowStrength = m_contactShadowStrength;
	if (m_environment.m_timeOfDayEnabled)
		ApplyTimeOfDayToShadowParams(night, highContrastShadowLook, shadowStrength, shadowSoftness, shadowPcfRadius, contactShadowStrength);

	stdShader.SetShadowStrength(shadowStrength);
	stdShader.SetShadowSoftness(shadowSoftness);
	stdShader.SetShadowBias(m_shadowBias);
	stdShader.SetShadowBiasWorldLimit(m_shadowBiasWorldLimit);
	stdShader.SetShadowDistance(m_shadowDistance);
	stdShader.SetCascadeLambda(m_shadowCascadeLambda);
	stdShader.SetCascadeFade(m_shadowCascadeFade);
	stdShader.SetShadowNormalOffset(m_shadowNormalOffset);
	stdShader.SetShadowPcfRadius(shadowPcfRadius);
	stdShader.SetShadowContactHardening(m_shadowContactHardening);
	stdShader.SetContactShadowSettings(
		m_contactShadowEnabled,
		contactShadowStrength,
		m_contactShadowRayLength,
		m_contactShadowThickness,
		m_contactShadowFadeDistance,
		m_contactShadowDebugMode,
		m_contactShadowIndirectStrength,
		m_contactShadowContrast);
	ApplySpaceSkyAndEnvironmentLight();
}

void FrameRenderer::ApplyColorGradingSettingsToPostProcess()
{
	auto& post = ShaderManager::Instance().PostProcess();
	PostProcessShader::ColorGradingSettings grade{};
	// 設定画面の「明るさ」は最終露出への倍率として掛ける（環境・天気が決める露出は崩さない）。
	grade.exposure = m_finalExposure * UserSettings::Get().brightness;
	grade.contrast = m_colorGradeContrast;
	grade.saturation = m_colorGradeSaturation;
	grade.temperature = m_colorGradeTemperature;
	grade.tint = m_colorGradeTint;
	grade.shadowLift = m_colorGradeShadowLift;
	grade.shadowThreshold = m_colorGradeShadowThreshold;
	grade.lift = m_colorGradeLift;
	grade.gamma = m_colorGradeGamma;
	grade.gain = m_colorGradeGain;

	post.SetColorGradingSettings(grade);
	// ディザは Color Grading と同じく「最終出力の見た目」の設定なので、ここでまとめて反映する。
	post.SetOutputDitherStrength(m_outputDitherStrength);
	post.SetColorGradingLut(
		(m_colorGradeLutLoaded && m_colorGradeLutIntensity > 0.0001f) ? &m_colorGradeLutTex : nullptr,
		m_colorGradeLutIntensity);
}

bool FrameRenderer::IsFsr3PassActive() const
{
	if (!m_useFSR3 || !m_fsr3.IsReady())
		return false;
	const bool upscaling = (m_internalWidth != m_displayWidth || m_internalHeight != m_displayHeight);
	// Frame Generation は Upscaler の dilated depth / MV を入力に使うので、
	// 等倍描画でも Native AA として Upscaler を回す。
	const bool frameGeneration = m_fsr3FrameGenEnabled && m_fsr3FrameGen.IsReady();
	return upscaling || frameGeneration;
}

void FrameRenderer::ApplyFsr3RuntimeRequests()
{
	// Release x64 のように起動時に FSR3 の初期化を省いた構成では、UI で「FSR3 Enable」を
	// ON にしても Upscaler が未作成のままで何も起きなかった。ここで遅延初期化する。
	if (m_useFSR3 && !m_fsr3.IsReady())
	{
		Dx12Device::Instance().WaitForGpu();
		if (m_fsr3.Init(Dx12Device::Instance().GetDevice(), m_displayWidth, m_displayHeight))
		{
			Debug::Logger::Instance().Info("FSR3", "FSR3 upscaler initialized on demand (%ux%u)", m_displayWidth, m_displayHeight);
			m_fsr3LoggedConfig = false;
			m_fsr3LoggedFirstDispatch = false;
			m_fsrResetHistoryThisFrame = true;
			if (m_fsr3FrameGenEnabled)
				m_fsr3FrameGenApplyRequested = true;
		}
		else
		{
			m_useFSR3 = false;
			Debug::Logger::Instance().Warn("FSR3", "FSR3 on-demand init failed: %s", m_fsr3.GetLastError());
		}
	}

	if (!m_fsr3FrameGenApplyRequested)
		return;
	m_fsr3FrameGenApplyRequested = false;

	auto& dev = Dx12Device::Instance();
	dev.WaitForGpu();

	// SwapChain を差し替える前に、旧 SwapChain に登録した補間コールバックを外す。
	m_fsr3FrameGen.Term();
	m_fsr3HudlessRT.Term();

	const bool wantSwapChain = m_fsr3FrameGenEnabled && m_useFSR3 && m_fsr3.IsReady();
	const bool swapChainOk = dev.SetFrameInterpolationSwapChainEnabled(wantSwapChain);

	RecreateFsr3FrameGeneration();
	if (wantSwapChain && !swapChainOk)
	{
		m_fsr3FrameGenInitFailed = true;
		m_fsr3FrameGenLastError = "frame interpolation swapchain creation failed";
	}
	else if (m_fsr3FrameGenEnabled && !wantSwapChain)
	{
		m_fsr3FrameGenInitFailed = true;
		m_fsr3FrameGenLastError = "FSR3 Upscaler is not ready (enable FSR3 first)";
	}

	// Upscaler の入力解像度比が変わる（Native AA へ入る/出る）ので、テンポラル履歴を作り直す。
	m_fsrResetHistoryThisFrame = true;
}

void FrameRenderer::ReleaseGpuResources()
{
	m_sceneSsrTex.Term();
	m_sceneSsrRT.Term();
	m_screenSpaceReflectionPass.Term();
	m_hzbOcclusion.Term();
	m_hzbHasHistory = false;
	m_hzbInitializedWidth = 0;
	m_hzbInitializedHeight = 0;
	DxrReflection::InstanceRef().Term();
	m_gtaoRawTex.Term();
	m_gtaoRawRT.Term();
	m_sceneAoTex.Term();
	m_sceneAoRT.Term();
	m_gtao.Term();
	m_ssgiRawTex.Term();
	m_ssgiRawRT.Term();
	m_sceneSsgiTex.Term();
	m_sceneSsgiRT.Term();
	m_ssgi.Term();
	m_scenePlainFogTex.Term();
	m_scenePlainFogRT.Term();
	m_plainFog.Term();
	m_sceneIndicatorTex.Term();
	m_sceneIndicatorRT.Term();
	m_groundIndicator.Term();
	m_shadowQuery.Term();
	m_sceneFogHalfTex.Term();
	m_sceneFogHalfRT.Term();
	m_sceneFogTex.Term();
	m_sceneFogRT.Term();
	m_volumetricFog.Term();
	m_gbufferPbrExtraTex.Term();
	m_gbufferPbrExtraRT.Term();
	m_gbufferAlbedoTex.Term();
	m_gbufferAlbedoRT.Term();
	m_gbufferEmissiveTex.Term();
	m_gbufferEmissiveRT.Term();
	m_gbufferMaterialTex.Term();
	m_gbufferMaterialRT.Term();
	m_gbufferNormalRoughnessTex.Term();
	m_gbufferNormalRoughnessRT.Term();
	m_sceneTex.Term();
	m_sceneRT.Term();
	m_postTex.Term();
	m_postRT.Term();
	m_gamePreviewTex.Term();
	m_gamePreviewRT.Term();
	m_colorGradeLutTex.Term();
	m_gameScreenTex.Term();
	m_gameScreenRT.Term();
	m_motionVectorsTex.Term();
	m_motionVectorsRT.Term();
	m_ssrTemporalHistory.Term();
	m_ssgiTemporalHistory.Term();
	m_gtaoTemporalHistory.Term();
	m_taaTemporalHistory.Term();
	m_temporalDepthHistoryTex.Term();
	m_temporalDepthHistoryRT.Term();
	m_temporalAccumulation.Term();
	// SwapChain に登録した補間コールバックを外してから Upscaler の共有リソースを捨てる。
	m_fsr3FrameGen.Term();
	m_fsr3HudlessRT.Term();
	m_fsr3OpaqueColorRT.Term();
	m_fsr3ReactiveRT.Term();
	m_fsr3.Term();
}

bool FrameRenderer::Initialize()
{
#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	// Release x64 direct-run は Debug と同じ安全経路で起動する。
	// 内部解像度を下げると FSR3/アップスケール経路に入るため、起動直後は等倍に固定する。
	m_renderScale = 1.0f;
#else
	m_renderScale = RenderConfig::kDefaultRenderScale;
#endif
	ComputeInternalResolution();
	Debug::Logger::Instance().Info("Upscale", "RenderScale=%.2f internal=%ux%u output=%ux%u", m_renderScale, m_internalWidth, m_internalHeight, m_displayWidth, m_displayHeight);

	if (!CreateSizeDependentTargets()) return false;
	InitPostEffectShaders();

	// モーションベクトルパスとFSR3アップスケーラを初期化する。
	if (!m_motionVectorsPass.Init(Dx12Device::Instance().GetDevice())) return false;
	InitFsr3Upscaler(true);
	RecreateFsr3FrameGeneration();
	return true;
}

void FrameRenderer::ApplyStartupQuality()
{
#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	// Release x64 direct-run は Debug と同じ起動安定性を優先する。
	// 黒画面の切り分けが終わるまでは、高度なポスト処理/RT/DXR/FSR3を起動時に有効化しない。
	m_renderQualityPreset = RenderQualityPreset::Custom;
	m_enableTAA = false;
	m_enableSSRTemporal = false;
	m_enableSSGITemporal = false;
	m_enableGTAOTemporal = false;
	m_useFSR3 = false;
	m_ssrSettings.enable = false;
	m_ssgiSettings.enable = false;
	m_gtaoSettings.enable = false;
	m_volumetricFogSettings.enable = false;
	m_dxrReflectionSettings.enable = false;
	m_preferHDR10Output = false;
	m_fsrResetHistoryThisFrame = true;
	InvalidateTemporalHistories();
	Debug::Logger::Instance().Info("Startup", "Release x64 uses Debug-like release-editor startup settings.");
#else
	ApplyRenderQualityPreset(RenderQualityPreset::High);
#endif
}

void FrameRenderer::ResetTemporalState()
{
	m_hasPrevViewProj = false;
	m_prevActiveCamera = nullptr;
	m_hasPrevCutCheck = false;
	InvalidateTemporalHistories();
}

void FrameRenderer::NotifySceneSerial(uint64_t sceneSerial)
{
	if (sceneSerial == m_lastSeenSceneChangeSerial)
		return;
	m_lastSeenSceneChangeSerial = sceneSerial;
	ResetTemporalState();
}

void FrameRenderer::ApplyPendingSkyRequests()
{
	auto& stdShader = ShaderManager::Instance().Standard();
		if (m_pendingProceduralSkyRequest)
		{
			m_pendingProceduralSkyRequest = false;
			stdShader.ClearHdriEnvironment();
			InvalidateTemporalHistories();
		}

		if (m_pendingRealIblRebuildRequest && !stdShader.IsHdriEnvironmentLoading())
		{
			m_pendingRealIblRebuildRequest = false;
			ApplyShadowSettingsToStandardShader(false);
			try
			{
				Debug::CpuScope _cpuScope("App/Environment/RebuildRealIblResources");
				m_environment.m_pbrHdriLoaded = stdShader.RebuildRealIblResources() && stdShader.HasExternalHdriEnvironment();
			}
			catch (...)
			{
				m_environment.m_pbrHdriLoaded = false;
				Debug::Logger::Instance().Error("HDRI", "RebuildRealIblResources threw an exception.");
			}
		}

		m_environment.m_pbrHdriLoaded = stdShader.HasExternalHdriEnvironment() && stdShader.IsRealIblReady();
}

void FrameRenderer::PublishShadowQueryResults()
{
	if (m_shadowQueryEnabled && m_shadowQuery.IsReady())
	{
		RuntimeShadowQuery::Result fetched[RuntimeShadowQuery::kMaxPoints]{};
		uint32_t fetchedCount = 0;
		uint64_t fetchedFrame = 0;
		if (m_shadowQuery.TryFetchResults(fetched, fetchedCount, fetchedFrame))
		{
			RuntimeShadowQuery::PublishResults(fetched, fetchedCount, fetchedFrame);
		}
		m_shadowQueryLatencyFrames = RuntimeShadowQuery::GetResultLatencyFrames();
	}
}

void FrameRenderer::DrawToBackBuffer()
{
	ShaderManager::Instance().PostProcess().Draw(&m_postTex);
}

void FrameRenderer::SubmitFrameGeneration(bool editorUiVisible)
{
		auto& dev = Dx12Device::Instance();
		const bool wantGenerate =
			m_fsr3FrameGenEnabled && m_fsr3FrameGen.IsReady() && m_fsr3FrameGenInputsThisFrame &&
			dev.IsFrameInterpolationSwapChainEnabled() &&
			(!editorUiVisible || m_fsr3FrameGenAllowWithEditorUi);

		m_fsr3FrameGenActiveThisFrame = false;
		RuntimeDisplaySettings::SetFrameGenerationActive(false);
		if (dev.IsFrameInterpolationSwapChainEnabled() && m_fsr3FrameGen.IsReady())
		{
			uint32_t debugFlags = 0;
			if (m_fsr3FrameGenDebugTearLines) debugFlags |= FFX_FRAMEINTERPOLATION_DISPATCH_DRAW_DEBUG_TEAR_LINES;
			if (m_fsr3FrameGenDebugView)      debugFlags |= FFX_FRAMEINTERPOLATION_DISPATCH_DRAW_DEBUG_VIEW;
			m_fsr3FrameGenActiveThisFrame = m_fsr3FrameGen.ConfigureSwapChain(
				dev.GetSwapChain(), wantGenerate, debugFlags, m_fsr3FrameGenOnlyInterpolated);
			m_fsr3FrameGenLastError = m_fsr3FrameGen.GetLastError();
			// 実際に中間フレームを作ったかどうか（wantGenerate が偽なら作っていない）。
			RuntimeDisplaySettings::SetFrameGenerationActive(m_fsr3FrameGenActiveThisFrame && wantGenerate);
		}
		// 自動ベンチマークで補間が表示まで回っているかを PROJECT1_BENCH_PROBE=FrameGen/ で見る。
		// 補間の回数は SwapChain が Present 時に補間コールバックを呼んだ回数。
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			Debug::CpuScopeProfiler::Record("FrameGen/fi swapchain", dev.IsFrameInterpolationSwapChainEnabled() ? 1.0 : 0.0);
			Debug::CpuScopeProfiler::Record("FrameGen/generating", (m_fsr3FrameGenActiveThisFrame && wantGenerate) ? 1.0 : 0.0);
			Debug::CpuScopeProfiler::Record("FrameGen/interpolated total", static_cast<double>(m_fsr3FrameGen.GetDispatchCount()));
		}
		m_fsr3FrameGenInputsThisFrame = false;
}

void FrameRenderer::ApplyUserGraphicsSettings(const UserSettings::Data& d, const UserSettings::Data& prev, bool first, bool defaultUseFsr3)
{
	bool graphicsChanged = false;
	if (first || d.upscaling != prev.upscaling || d.frameGeneration != prev.frameGeneration)
	{
		// ネイティブかつフレーム生成なしなら、FSR3 の使い方は起動時の構成（AA として使う等）に任せる。
		const bool needFsr3 = d.upscaling != UserSettings::Upscaling_Native || d.frameGeneration;
		m_useFSR3 = needFsr3 ? true : defaultUseFsr3;
		SetRenderScaleAndRecreate(UserSettings::RenderScaleForUpscaling(d.upscaling));
		if (m_fsr3FrameGenEnabled != d.frameGeneration)
		{
			m_fsr3FrameGenEnabled = d.frameGeneration;
			m_fsr3FrameGenApplyRequested = true;
		}
		graphicsChanged = true;
	}
	if (first || d.shadowQuality != prev.shadowQuality)
	{
		// 低: 近くだけ・縁が硬い影 / 中 / 高: 遠くまで・柔らかい縁。
		static constexpr float kShadowDistance[] = { 120.0f, 200.0f, 320.0f };
		static constexpr float kShadowPcf[] = { 0.60f, 1.00f, 1.25f };
		const int q = std::clamp(d.shadowQuality, 0, 2);
		m_shadowDistance = kShadowDistance[q];
		m_shadowPcfRadius = kShadowPcf[q];
		m_contactShadowEnabled = q > 0;
		graphicsChanged = true;
	}
	// 品質の段（0=低 .. 3=最高）。各エフェクトのオン／オフだけでなく、細かさ（方向数・ステップ数・
	// レイマーチの回数・反射の解像度・影の距離）もこの段で変える。カスタムの時は個別の設定から推定する。
	auto qualityTier = [](const UserSettings::Data& s)
	{
		if (s.graphicsPreset >= 0 && s.graphicsPreset < UserSettings::Preset_Custom) return s.graphicsPreset;
		if (s.upscaling == UserSettings::Upscaling_Native && s.shadowQuality >= UserSettings::Quality_High) return 3;
		return std::clamp(s.shadowQuality, 0, 2);
	};
	const int tier = qualityTier(d);
	const bool tierChanged = first || tier != qualityTier(prev);
	if (tierChanged)
	{
		static constexpr int   kAoDirections[] = { 2, 4, 4, 6 };
		static constexpr int   kAoSteps[] = { 1, 2, 2, 3 };
		static constexpr float kAoStrength[] = { 1.15f, 1.35f, 1.55f, 1.65f };
		static constexpr int   kGiDirections[] = { 2, 3, 4, 6 };
		static constexpr int   kGiSteps[] = { 1, 2, 2, 3 };
		static constexpr int   kFogSteps[] = { 16, 32, 64, 96 };
		static constexpr float kFogScale[] = { 0.5f, 0.5f, 0.5f, 0.75f };
		static constexpr int   kRtDivisor[] = { 4, 4, 4, 2 };
		static constexpr float kSharpness[] = { 0.30f, 0.24f, 0.18f, 0.12f };
		m_gtaoSettings.directionCount = kAoDirections[tier];
		m_gtaoSettings.stepCount = kAoSteps[tier];
		m_gtaoSettings.strength = kAoStrength[tier];
		m_ssgiSettings.directionCount = kGiDirections[tier];
		m_ssgiSettings.stepCount = kGiSteps[tier];
		m_volumetricFogSettings.stepCount = kFogSteps[tier];
		m_volumetricFogSettings.renderScale = kFogScale[tier];
		m_dxrReflectionSettings.traceResolutionDivisor = kRtDivisor[tier];
		m_fsrSharpnessOverrideEnable = true;
		m_fsrSharpnessOverride = kSharpness[tier];
		graphicsChanged = true;
	}
	if (UserSettings::HasCapability(UserSettings::Cap_AdvancedEffects) &&
		(first || d.ambientOcclusion != prev.ambientOcclusion || d.indirectLighting != prev.indirectLighting))
	{
		m_gtaoSettings.enable = d.ambientOcclusion;
		m_enableGTAOTemporal = d.ambientOcclusion;
		m_ssgiSettings.enable = d.indirectLighting;
		m_enableSSGITemporal = d.indirectLighting;
		graphicsChanged = true;
	}
	if (UserSettings::HasCapability(UserSettings::Cap_VolumetricFog) &&
		(first || d.volumetricFog != prev.volumetricFog))
	{
		m_volumetricFogSettings.enable = d.volumetricFog && m_volumetricFog.IsReady();
		graphicsChanged = true;
	}
	if (UserSettings::HasCapability(UserSettings::Cap_RayTracing) && (first || d.rayTracedReflections != prev.rayTracedReflections))
	{
		m_dxrReflectionSettings.enable = d.rayTracedReflections;
		graphicsChanged = true;
	}
	if (graphicsChanged)
	{
		ClampRenderTechnologySettings();
		InvalidateTemporalHistories();
		m_fsrResetHistoryThisFrame = true;
	}
}
