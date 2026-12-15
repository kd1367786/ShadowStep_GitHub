#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Renderer/RenderConfig.h"
#include "Framework/Environment/EnvironmentController.h"
#include "Framework/Runtime/UserSettings.h"
#include <functional>
#include <memory>
#include <Windows.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>
#include <cstring>
#include "Framework/Graphics/Resources/RenderTarget.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/UpscalingShader/MotionVectorsPass.h"
#include "Framework/Graphics/Upscaling/Fsr3Upscaler.h"
#include "Framework/Graphics/Upscaling/Fsr3FrameGenerator.h"
#include "Framework/Shader/GTAOShader/GtaoShader.h"
#include "Framework/Shader/SSGIShader/SsgiShader.h"
#include "Framework/Shader/VolumetricFogShader/VolumetricFogShader.h"
#include "Framework/Shader/PlainFogShader/PlainFogShader.h"
#include "Framework/Shader/GroundIndicatorShader/GroundIndicatorShader.h"
#include "Framework/Shader/ShadowQueryShader/ShadowQueryPass.h"
#include "Framework/Shader/TemporalAccumulationShader/TemporalAccumulationShader.h"
#include "Framework/Shader/HZBOcclusionShader/HZBOcclusionBuffer.h"
#include "Framework/Environment/SolarPosition.h"
#include "Framework/Graphics/Device/Sprite2DPassTarget.h"
#include "Framework/Graphics/RayTracing/DxrReflection.h"
#include "Framework/Shader/SSRShader/ScreenSpaceReflectionFullscreenPass.h"
#include "Framework/Shader/DeferredLightingShader/DeferredLightingFullscreenPass.h"
#include <DirectXMath.h>
#include <SimpleMath.h>

class Camera;

// 1 フレーム分の描画パイプライン (シーン → アップスケール準備 → 画面空間エフェクト合成 → Bloom → エディタプレビュー) と、
// それに使う内部解像度の RT / テンポラル履歴 / 各パスの GPU リソースを持つ。
// 描画設定 (品質・有効フラグ・強さなど) と、時刻・天候 (EnvironmentController) もここで持つ。
// ウィンドウや入力は知らず、表示サイズは SetDisplayMode で受け取る。
class ENGINECORE_API FrameRenderer
{
public:
	// 1 フレームの描画中だけ有効な値。Application::Execute が用意して渡す。
	struct FrameContext
	{
		ID3D12GraphicsCommandList* cmd = nullptr;
		bool  runGameSimulation = false;
		float effectDeltaSeconds = 0.0f;
		const Camera* camForFrame = nullptr;
		DirectX::XMFLOAT4X4 gtaoProjectionForFrame{};
		DirectX::XMFLOAT4X4 gtaoInvProjectionForFrame{};
		bool hasGtaoProjectionForFrame = false;
		bool hasGtaoInvProjectionForFrame = false;
		bool hasObjectVelocityCandidatesThisFrame = true;
		bool cameraCutThisFrame = false;
		bool editorFreeCameraFrame = false;

		// 出力: CPU 計測 (ms)。
		double sceneDrawMs = 0.0;
		double motionVectorMs = 0.0;
	};

	struct TemporalHistoryTarget
	{
		RenderTarget rt[RenderConfig::kTemporalHistoryBufferCount];
		Texture tex[RenderConfig::kTemporalHistoryBufferCount];
		bool valid = false;
		uint32_t index = 0;

		void Term()
		{
			for (int i = 0; i < RenderConfig::kTemporalHistoryBufferCount; ++i)
			{
				tex[i].Term();
				rt[i].Term();
			}
			valid = false;
			index = 0;
		}
	};

	// エディタ側の処理を描画の決まった位置で呼ぶための口。
	// 基盤はエディタのクラスを知らないので、Application (アプリ側) がエディタとつないで登録する。
	// 未登録の項目は何もしない (エディタ無しでも描画できる)。
	struct EditorHooks
	{
		// Edit 中、Scene の PreDraw より前に FreeCamera を公開する (ライト/LOD の距離判定を合わせるため)。
		std::function<void()> preDrawFreeCamera;
		// Scene の PreDraw の後に、エディタの PreDraw (最終描画カメラの確定など) を行う。
		std::function<void()> preDrawEditor;
		// このフレームの描画カメラがエディタの FreeCamera か。
		std::function<bool()> isFreeCameraActive;
		// Game ビュー用プレビューテクスチャを作り直した時に、新しいテクスチャを渡す。
		std::function<void(Texture* texture, uint32_t width, uint32_t height)> setGameViewTexture;
	};
	void SetEditorHooks(EditorHooks hooks) { m_editorHooks = std::move(hooks); }

	FrameRenderer() = default;

	// 内部 HDR シーンカラーの形式。Effekseer など外部の描画もこれに合わせる。
	static constexpr DXGI_FORMAT kSceneColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	FrameRenderer(const FrameRenderer&) = delete;
	FrameRenderer& operator=(const FrameRenderer&) = delete;

	// 表示 (スワップチェイン) の解像度とフルスクリーン状態。ウィンドウ変更時に Application から呼ぶ。
	void SetDisplayMode(uint32_t width, uint32_t height, bool fullScreen);
	// 終了時に呼ぶ。SRV アロケータを使う GPU リソースを、デバイス破棄前にまとめて解放する。
	void ReleaseGpuResources();
	// 起動時に一度呼ぶ。SetDisplayMode の後、Dx12Device / ShaderManager の初期化後に呼ぶこと。
	bool Initialize();
	// 起動直後の描画品質 (プリセット) を決める。ユーザー設定はこの後に重ねる。
	void ApplyStartupQuality();

	// ---- フレームごとの処理 (Application::Execute から呼ぶ) ----
	// 前フレームの行列・カメラとテンポラル履歴を破棄する。エディタ/Play 切り替え時などに呼ぶ。
	void ResetTemporalState();
	// Scene が切り替わったら (serial が変わったら) 前 Scene の履歴を破棄する。前 Scene の残像を防ぐ。
	void NotifySceneSerial(uint64_t sceneSerial);
	// エディタから要求された手続き型空への切り替えと、実 IBL の再構築をフレーム境界で行う。
	void ApplyPendingSkyRequests();
	// 前フレームまでに GPU が書き終えた日向判定の結果を、ECS から読めるよう配る。
	void PublishShadowQueryResults();
	// ポストプロセス済みの HDR 画像を、トーンマップしてバックバッファへ描く。
	void DrawToBackBuffer();
	// Present 前に呼ぶ。Frame Generation が有効なら SwapChain に補間を要求する。エディタ UI 表示中は既定で補間しない。
	void SubmitFrameGeneration(bool editorUiVisible);
	// 設定画面 (UserSettings) のグラフィック項目を描画設定へ反映する。first は初回適用、defaultUseFsr3 はネイティブ時の FSR3 既定値。
	void ApplyUserGraphicsSettings(const UserSettings::Data& d, const UserSettings::Data& prev, bool first, bool defaultUseFsr3);

	uint32_t GetInternalWidth() const { return m_internalWidth; }
	float    GetRenderScale() const { return m_renderScale; }
	bool     IsFsr3Enabled() const { return m_useFSR3; }
	bool     PrefersHdr10Output() const { return m_preferHDR10Output; }
	// エディタの Game ビューポートに表示する、トーンマップ済み LDR プレビュー。
	Texture& GetEditorPreviewTexture() { return m_gamePreviewTex; }
	// 解像度倍率の変更で内部 RT の作り直しが要求されていたら true を返し、要求を消す。
	bool     ConsumeRenderScaleRecreateRequest()
	{
		const bool requested = m_pendingRenderScaleRecreate;
		m_pendingRenderScaleRecreate = false;
		return requested;
	}
	uint32_t GetInternalHeight() const { return m_internalHeight; }
	// 時刻・天候の制御。
	EnvironmentController& Environment() { return m_environment; }

	void RenderFrame(FrameContext& ctx);

	// ---- 描画設定 ----
	// 描画技術を実行中に切り替えるための補助関数。
	void SetSSGIEnabled(bool enabled);
	void SetGTAOEnabled(bool enabled);
	void SetVolumetricFogEnabled(bool enabled);
	void SetPlainFogEnabled(bool enabled);
	void SetSSREnabled(bool enabled);
	void SetFSR3Enabled(bool enabled);
	void SetSSGIIntensity(float intensity);
	void SetGTAOStrength(float strength);
	void SetVolumetricFogDensity(float density);
	void SetPlainFogDensity(float density);
	void SetFSR3Sharpness(float sharpness, bool enableOverride = true);
	void ApplyRuntimePlainFogSettingRequests();
	void ApplyRenderTechnologyCleanPreset();
	void ApplyRenderTechnologyStrongCheckPreset();
	void ApplyRenderQualityPreset(RenderQualityPreset preset);
	void SetRenderScaleAndRecreate(float scale);
	void ClampRenderTechnologySettings();
	void ApplyShadowSettingsToStandardShader(bool refreshTimeOfDay = true);
	// ApplyShadowSettingsToStandardShader の段階。
	struct ShadowNightSync
	{
		bool transition = false;
		bool nightPhaseActive = false;
		float fadeStartSunHeight = 0.0f;
		float shadowVisibility = 1.0f;
	};
	void ApplyTimeOfDayToShadowParams(const ShadowNightSync& night, bool highContrastShadowLook,
		float& shadowStrength, float& shadowSoftness, float& shadowPcfRadius, float& contactShadowStrength) const;
	void ApplySpaceSkyAndEnvironmentLight();
	void ApplyColorGradingSettingsToPostProcess();
	// FSR3 の Upscaler パスを通すかどうか（アップスケール時、または Frame Generation 有効時）。
	bool IsFsr3PassActive() const;
	// FSR3 Upscaler の遅延初期化と、Frame Generation の ON/OFF（SwapChain 差し替え）を適用する。
	// どちらもコマンドリストを開く前（BeginFrame 前）に呼ぶ。
	void ApplyFsr3RuntimeRequests();
	SsgiShader::Settings& GetSSGISettings() { return m_ssgiSettings; }
	GtaoShader::Settings& GetGTAOSettings() { return m_gtaoSettings; }
	VolumetricFogShader::Settings& GetVolumetricFogSettings() { return m_volumetricFogSettings; }
	PlainFogShader::Settings& GetPlainFogSettings() { return m_plainFogSettings; }
	ScreenSpaceReflectionSettings& GetSSRSettings() { return m_ssrSettings; }
	DxrReflection::Settings& GetDXRReflectionSettings() { return m_dxrReflectionSettings; }

	// ウィンドウサイズ・解像度倍率が変わった時に呼ぶ。内部解像度の RT を作り直す。
	bool RecreateSizeDependentResources(uint32_t width, uint32_t height);
	// テンポラル履歴 (TAA / SSR / SSGI / GTAO) を破棄する。
	void InvalidateTemporalHistories();

private:
	EditorHooks m_editorHooks;
	// 描画設定を直接読み書きする協調クラス (所有する環境制御と、エディタの描画設定ウィンドウ)。
	friend class EnvironmentController;
	friend class RenderSettingsWindow;

	bool CreateInternalDepthTarget(uint32_t width, uint32_t height);
	void ReleaseSizeDependentResources();
	bool EnsureFsr3ReactiveTargets();
	bool ApplyTemporalHistoryPass(
		ID3D12GraphicsCommandList* cmd,
		const char* passName,
		RenderTarget*& sceneColorRT,
		Texture*& sceneColorTex,
		TemporalHistoryTarget& history,
		const TemporalAccumulationShader::Settings& settings,
		D3D12_GPU_DESCRIPTOR_HANDLE currentDepthSrv,
		bool hasDepthSrv,
		bool forceReset);
	// FSR3 Frame Generation のコンテキストと中間フレーム用 RT を作り直す。
	// 起動時とリサイズ時の両方から呼ぶ。失敗しても FSR3 Upscaler 側は動き続ける。
	void RecreateFsr3FrameGeneration();

	// 起動時とリサイズ時に共通の、解像度依存リソースとシェーダーの準備。
	void ComputeInternalResolution();
	bool CreateTargetWithSrv(RenderTarget& rt, Texture& tex, uint32_t width, uint32_t height, DXGI_FORMAT format, bool allowUav = false);
	bool InitTemporalHistoryTarget(TemporalHistoryTarget& history, const char* label);
	bool CreateSizeDependentTargets();
	void InitPostEffectShaders();
	void InitFsr3Upscaler(bool startup);

	void RenderScene(FrameContext& ctx);
	// RenderScene の段階。
	void BeginSceneTargets(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv);
	// PreDraw を通してこのフレームの描画カメラを確定する。
	void UpdateFrameCamera(FrameContext& ctx);
	// PointFog 数の変化・独立ステージ描画・カメラカットで、テンポラル履歴を捨てる。
	void InvalidateTemporalHistoryForFrame(FrameContext& ctx);
	// 同じカメラのまま視点が1フレームで飛んだか（位置・向き・視野角の不連続）。前フレーム値も更新する。
	bool DetectCameraDiscontinuity(const Camera* cam);
	// FSR3 / Native TAA のサブピクセルジッターを投影行列へ入れる。
	void ApplyTemporalJitter(Camera* activeCam);
	void SetupHzbOcclusionForFrame();
	void PublishFrameProjection(FrameContext& ctx, Camera* activeCam);
	void DrawSceneGeometry(FrameContext& ctx, D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv);
	void DrawDeferredLighting(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv);
	void BuildHzbForNextFrame(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv);
	void DispatchShadowQueries(ID3D12GraphicsCommandList* cmd);
	void CaptureFsr3ReactiveOpaqueColor(ID3D12GraphicsCommandList* cmd);
	void GenerateFsr3ReactiveMask(ID3D12GraphicsCommandList* cmd);

	// シーン深度の状態遷移。内部深度が無い時は Device の深度バッファを遷移させる。
	void TransitionInternalDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);
	void TransitionSceneDepth(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);
	// 読み取り状態へ遷移し、深度 SRV を返す (使えなければ ptr == 0)。
	D3D12_GPU_DESCRIPTOR_HANDLE TransitionSceneDepthForRead(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES state);

	void PrepareUpscale(FrameContext& ctx);
	// PrepareUpscale の段階。転置済み (HLSL 用) の行列。
	struct MotionVectorMatrices
	{
		DirectX::XMFLOAT4X4 viewProj{};
		DirectX::XMFLOAT4X4 invViewProj{};
		DirectX::XMFLOAT4X4 prevViewProj{};
	};
	void DrawMotionVectors(FrameContext& ctx, const MotionVectorMatrices& matrices, bool drawCamera, bool drawObjects);
	void RenderGameComposite(FrameContext& ctx);

	// 画面空間ポストパスで共有するフレーム情報。colorRT/colorTex は各パスの出力で更新される。
	struct PostPassContext
	{
		ID3D12GraphicsCommandList* cmd = nullptr;
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrv{};
		bool hasDepthSrv = false;
		bool temporalLightingReset = false;
		RenderTarget* colorRT = nullptr;
		Texture* colorTex = nullptr;
		DirectX::XMFLOAT4X4 cameraInvView{};
		DirectX::XMFLOAT4X4 cameraInvProj{};
		DirectX::XMFLOAT4X4 cameraViewProj{};
		DirectX::XMFLOAT3 cameraPosition{};
		DirectX::XMFLOAT4X4 jitteredProj{};
		DirectX::XMFLOAT4X4 jitteredInvProj{};
	};
	struct PassWarnings;
	PostPassContext MakePostPassContext(FrameContext& ctx, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv, bool hasDepthSrv,
		bool temporalLightingReset, RenderTarget* colorRT, Texture* colorTex) const;
	void SetPostPassOutput(PostPassContext& post, RenderTarget& rt, Texture& tex);
	bool CanRunPostPass(bool enabled, bool ready, bool hasDepthSrv, PassWarnings& warnings, const char* category) const;
	TemporalAccumulationShader::Settings MakeLightingTemporalSettings(float historyWeight, float clampMarginLimit) const;
	void RenderDxrReflectionPass(PostPassContext& post);
	void RenderSsgiPass(PostPassContext& post);
	void RenderGtaoPass(PostPassContext& post);
	void RenderVolumetricFogPass(PostPassContext& post);
	// 太陽の光芒・光条・ゴースト・ベーリンググレア。深度で太陽の隠れ具合を測ってシーンへ加算する。
	void RenderSunGlarePass(PostPassContext& post);
	void RenderPlainFogPass(PostPassContext& post);
	void RenderGroundIndicatorPass(PostPassContext& post);
	void RenderTaaPass(PostPassContext& post, bool discontinuousFrame);

	// RenderGameComposite の後段 (テンポラル履歴の保存とゲーム画面への解決)。
	bool IsTemporalDtSpike() const;
	bool AnimatedDetailUvStateChanged() const;
	void StoreTemporalDepthHistory(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE depthSrv, bool hasDepthSrv);
	void CopySceneToGameScreen(ID3D12GraphicsCommandList* cmd, RenderTarget& sceneColorRT, Texture& sceneColorTex);
	struct Fsr3CameraParams
	{
		float nearZ = 0.1f;
		float farZ = 1000.0f;
		float fovY = 1.04719755f; // 60度。
	};
	Fsr3CameraParams ResolveFsr3CameraParams(const Camera* cam);
	float ResolveFsr3Sharpness() const;
	void RenderFsr3Upscale(FrameContext& ctx, RenderTarget& sceneColorRT);
	void SubmitFsr3FrameGenInputs(float dtSec, bool reset, const Fsr3CameraParams& camera);
	void RenderBloomAndOverlays(FrameContext& ctx);
	void RenderEditorPreview(FrameContext& ctx);

	uint32_t m_displayWidth = 0;
	uint32_t m_displayHeight = 0;
	bool     m_displayFullScreen = false;

	// 時刻・太陽・天候。ライティングとフォグを通じて描画設定を書き換える。
	EnvironmentController m_environment{ *this };

	// 一度だけ出す警告ログの既出フラグ（パスごと）。
	struct PassWarnings
	{
		bool notReady = false;
		bool noDepth = false;
		bool drawFailed = false;
	};
	PassWarnings m_ssgiWarnings;
	PassWarnings m_gtaoWarnings;
	PassWarnings m_fogWarnings;

	// renderScale が 1.0 未満のときに使う内部深度。投影行列とモーションベクトルのずれを避けるため内部解像度に合わせる。
	Microsoft::WRL::ComPtr<ID3D12Resource>        m_internalDepth;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>  m_internalDsvHeap;
	UINT                                          m_internalDepthSrvIndex = UINT32_MAX;
	D3D12_RESOURCE_STATES                         m_internalDepthState = D3D12_RESOURCE_STATE_COMMON;

	HZBOcclusionBuffer  m_hzbOcclusion;

	uint32_t            m_hzbInitializedWidth = 0;

	uint32_t            m_hzbInitializedHeight = 0;

	bool                m_hzbHasHistory = false;

	DirectX::XMFLOAT4X4 m_hzbViewProj{};

	bool                m_hzbCullingActiveThisFrame = false;

	RenderTarget m_sceneRT;
	Texture      m_sceneTex;

	// Lit 不透明パスが書き込む GBuffer。
	// NormalRoughness: RGB = ビュー空間法線、A = 粗さ。
	// Material: R = メタリック、G = 粗さ、B = マテリアルAO、A = 有効フラグ。
	// Emissive / Albedo は Deferred Lighting と SSR から参照しやすいよう分離する。
	RenderTarget m_gbufferNormalRoughnessRT;
	Texture      m_gbufferNormalRoughnessTex;
	RenderTarget m_gbufferMaterialRT;
	Texture      m_gbufferMaterialTex;
	RenderTarget m_gbufferEmissiveRT;
	Texture      m_gbufferEmissiveTex;
	RenderTarget m_gbufferAlbedoRT;
	Texture      m_gbufferAlbedoTex;
	RenderTarget m_gbufferPbrExtraRT;
	Texture      m_gbufferPbrExtraTex;

	RenderTarget m_sceneSsrRT;

	Texture      m_sceneSsrTex;

	RenderTarget m_gtaoRawRT;

	Texture      m_gtaoRawTex;

	RenderTarget m_sceneAoRT;

	Texture      m_sceneAoTex;

	GtaoShader   m_gtao;

	RenderTarget m_ssgiRawRT;

	Texture      m_ssgiRawTex;

	RenderTarget m_sceneSsgiRT;

	Texture      m_sceneSsgiTex;

	SsgiShader   m_ssgi;

	RenderTarget m_sceneFogRT;

	Texture      m_sceneFogTex;

	RenderTarget m_sceneFogHalfRT;

	Texture      m_sceneFogHalfTex;

	VolumetricFogShader m_volumetricFog;

	RenderTarget m_scenePlainFogRT;

	Texture      m_scenePlainFogTex;

	PlainFogShader m_plainFog;

	RenderTarget m_sceneIndicatorRT;

	Texture      m_sceneIndicatorTex;

	GroundIndicatorShader m_groundIndicator;

	ShadowQueryPass m_shadowQuery;

	// アプリケーションが保持するポストエフェクト用パス。
	DeferredLightingFullscreenPass m_deferredLightingPass;
	ScreenSpaceReflectionFullscreenPass m_screenSpaceReflectionPass;

	RenderTarget m_gameScreenRT;
	Texture      m_gameScreenTex;

	// ポストプロセス出力。ブルーム適用後も、最終表示パスまでは HDR のまま保持する。
	RenderTarget m_postRT;
	Texture      m_postTex;

	// エディタの Game ビューポート表示用プレビュー。
	// ImGui が HDR の PostRT を直接読むとトーンマップを通らず明るすぎるため、毎フレーム LDR プレビューを作る。
	RenderTarget m_gamePreviewRT;
	Texture      m_gamePreviewTex;

	// FSR3 とテンポラル再投影用のモーションベクトル。内部解像度で生成する。
	RenderTarget m_motionVectorsRT;
	Texture      m_motionVectorsTex;

	// テンポラル蓄積・デノイズ用履歴。すべて内部解像度で保持する。
	TemporalAccumulationShader m_temporalAccumulation;
	TemporalHistoryTarget      m_ssrTemporalHistory;
	TemporalHistoryTarget      m_ssgiTemporalHistory;
	TemporalHistoryTarget      m_gtaoTemporalHistory;
	TemporalHistoryTarget      m_taaTemporalHistory;
	RenderTarget               m_temporalDepthHistoryRT;
	Texture                    m_temporalDepthHistoryTex;
	bool                       m_temporalDepthHistoryValid = false;

	MotionVectorsPass m_motionVectorsPass;

	Fsr3Upscaler       m_fsr3;

	RenderTarget       m_fsr3OpaqueColorRT; // 内部解像度・シーンと同じ HDR 形式

	RenderTarget       m_fsr3ReactiveRT;    // 内部解像度・R8_UNORM・UAV

	Fsr3FrameGenerator m_fsr3FrameGen;

	RenderTarget       m_fsr3HudlessRT;

	Texture                     m_colorGradeLutTex;

	// ---- 描画設定と、フレームをまたぐ描画状態 ----
	bool        m_pendingRenderScaleRecreate = false;

	RenderQualityPreset    m_renderQualityPreset = RenderQualityPreset::Custom;

	// 内部レンダー解像度の倍率。1.0 で表示解像度と同一、1.0 未満でアップスケール前提の低解像度描画。
	float        m_renderScale = 1.0f;
	uint32_t     m_internalWidth = 0;
	uint32_t     m_internalHeight = 0;

	// --- HZB オクルージョンカリング ---
	// GBuffer を描き終えたシーン深度から Hi-Z を作り、「次の」フレームの Meshlet カリングで使う。
	// 同じフレームの深度は自分自身を描く前には存在しないため、1フレーム遅れで運用する。
	bool                m_hzbOcclusionEnabled = true;
	// 内部解像度に対する縮小率。1/4 が既定。上げるほど精度は上がるが構築コストも上がる。
	uint32_t            m_hzbResolutionDivisor = 4;
	// 前フレームに HZB を作れたか。作れていないフレームはカリングを止める。
	// HZB を構築したときの ViewProj（ジッター込み・非転置）。
	// 1フレーム遅れ分のカメラ移動を吸収するための半径倍率。
	float               m_hzbConservativeScale = 1.15f;
	// 表示用。実際に Meshlet カリングが有効だったか。

	// SSR は Deferred PBR/IBL の後、SSGI/GTAO/Fog/FSR3 の前に合成する。
	// IBL を安定したベース反射、SSR を画面内ディテール反射として扱う。
	// SSR 合成後の色は SSR_Composite_PS のアルファマスクを使ってテンポラル安定化する。
	ScreenSpaceReflectionSettings m_ssrSettings;
	DxrReflection::Settings m_dxrReflectionSettings;

	// GTAO は FSR3/アップスケール前の内部解像度で適用する。
	// Raw AO を先にテンポラルデノイズし、その後シーンカラーへ合成する。
	GtaoShader::Settings m_gtaoSettings;

	// SSGI は Volumetric Fog / FSR3 の前に内部解像度で評価する。
	// Raw 間接光を先にテンポラル蓄積し、その後シーンカラーへ合成する。
	SsgiShader::Settings m_ssgiSettings;

	// Volumetric Fog も FSR3/アップスケール前の内部解像度で評価する。
	VolumetricFogShader::Settings m_volumetricFogSettings;
	VolumetricFogShader::SunGlareSettings m_sunGlareSettings;
	// 普通の距離霧。VolumetricFogとは別に、Depthから距離を見てシーン色へ霧色を混ぜる。

	// 地面投影インジケーター（視界コーン / 攻撃予告 / 影の範囲）。
	// 深度からワールドを復元してピクセル単位で範囲を描くので、メッシュを持たない。
	// 霧より後・Bloom より前に置く。ゲームプレイ上読めないと困る表示なので
	// 霧で霞ませず、輪の明るさは Bloom に拾わせる。
	bool         m_groundIndicatorEnabled = true;

	// ゲームプレイ用の日向判定。描画と同じシャドウマップを引く。
	// 物理レイと違い Collider の有無に依存しないので、見た目と判定が食い違わない。
	bool            m_shadowQueryEnabled = true;
	uint32_t        m_shadowQueryLastCount = 0;
	uint32_t        m_shadowQueryLatencyFrames = 0;
	PlainFogShader::Settings m_plainFogSettings;

	// Shadow / CSM の品質設定。毎フレーム StandardShader へ反映する。
	// 影の中に残る直接光は (1 - strength)。0.78 だと22%残り、落ち影が灰色にしか見えなかった。
	// 見た目だけの値で、ゲームの日向／影判定（ShadowQuery）はこの値を使わない。
	float m_shadowStrength = 0.94f;
	float m_shadowSoftness = 1.35f;
	float m_shadowBias = 0.00045f;
	// 受け側バイアスのワールド換算上限(m)。
	// shadowBias は正規化深度なので、カスケードの深度レンジ（上流キャスターを
	// 収めるため数百ユニット）を掛けると実バイアスが 0.1m 近くまで膨らみ、
	// 影がライト方向へずれてオブジェクトから離れて見える。ここで頭を抑える。
	float m_shadowBiasWorldLimit = 0.030f;
	float m_shadowDistance = 320.0f;
	float m_shadowCascadeLambda = 0.70f;
	float m_shadowCascadeFade = 12.0f;
	float m_shadowNormalOffset = 0.38f;
	float m_shadowPcfRadius = 1.20f;
	float m_shadowContactHardening = 0.35f;
	// Gameplay-only shadow edge. Independent from Environment Look, so it never forces the core shadow darker.
	bool  m_shadowOutlineEnabled = true;
	float m_shadowOutlineStrength = 1.25f;
	float m_shadowOutlineWidth = 3.40f;
	float m_shadowOutlineDarkness = 0.86f;
	bool  m_contactShadowEnabled = true;
	float m_contactShadowStrength = 1.18f;
	float m_contactShadowRayLength = 0.66f;
	float m_contactShadowThickness = 0.070f;
	float m_contactShadowFadeDistance = 150.0f;
	float m_contactShadowIndirectStrength = 0.12f;
	float m_contactShadowContrast = 0.86f;
	int   m_contactShadowDebugMode = 0;

	// 描画技術ウィンドウの状態。デバッグ表示は F11/F12 ではなく ImGui から制御する。
	int m_ssgiDebugMode = 0;
	int m_gtaoDebugMode = 0;
	int m_fogDebugMode = 0;
	bool m_fsrSharpnessOverrideEnable = false;
	float m_fsrSharpnessOverride = RenderConfig::kDefaultFsrSharpnessOverride;

	// ImGui操作の結果をフレーム境界で安全に反映するための遅延リクエスト。
	bool m_pendingProceduralSkyRequest = false;
	bool m_pendingRealIblRebuildRequest = false;

#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	// Release x64 の直接実行は Debug と同じ安定経路を優先する。
	// FSR3/TAA/Temporal系は起動後にUIから必要なものだけ有効化する。
	bool  m_enableTAA = false;
	bool  m_enableSSRTemporal = false;
	bool  m_enableSSGITemporal = false;
	bool  m_enableGTAOTemporal = false;
#else
	bool  m_enableTAA = true;
	bool  m_enableSSRTemporal = true;
	bool  m_enableSSGITemporal = true;
	bool  m_enableGTAOTemporal = true;
#endif
	bool  m_enableObjectMotionVectors = true;
	bool  m_autoSkipObjectMotionVectorsWhenStatic = true;
	int   m_temporalDebugMode = 0;
	float m_taaHistoryWeight = 0.78f;
	float m_ssrTemporalHistoryWeight = 0.46f;
	float m_ssgiTemporalHistoryWeight = 0.82f;
	float m_gtaoTemporalHistoryWeight = 0.66f;
	float m_temporalDepthReject = 0.0035f;
	float m_temporalClampMargin = 0.060f;
	float m_temporalMotionReject = 96.0f;
	float m_temporalReactiveFactor = 0.20f;

#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	bool               m_useFSR3 = false; // Release direct-run では起動直後のFSR3初期化を避ける。
#else
	bool               m_useFSR3 = true;  // renderScale < 1.0f のときはアップスケールに使う。
#endif
	bool               m_fsr3LoggedConfig = false;
	bool               m_fsr3LoggedFirstDispatch = false;

	// FSR3 reactive マスク。半透明/Effekseer パーティクルは動きベクトルを持たないため、
	// マスクが無いと FSR の履歴に引きずられて残像になる。不透明だけのカラー（Deferred 直後のコピー）と
	// 半透明込みのカラーの差から、Upscaler が「この画素は履歴を信用しない」を判断できるようにする。
	bool               m_fsr3ReactiveMaskEnabled = true;
	bool               m_fsr3ReactiveOpaqueCopiedThisFrame = false;
	bool               m_fsr3ReactiveGeneratedThisFrame = false;

	// --- FSR3 Frame Generation ---
	// Upscaler が Dispatch のたびに書き出す dilated depth / dilated MV /
	// reconstructed prev depth を Optical Flow と組み合わせ、前フレームと現フレームの
	// 中間フレームを生成する。Frame Generation 有効中は renderScale=1.0 でも
	// FSR3 Upscaler を Native AA として動かし、入力を揃える。
	//
	// 表示は FidelityFX の Frame Interpolation SwapChain が担当する。
	// Present 1 回につき「補間フレーム → 実フレーム」の 2 枚を、ペーシングを取りながら提示する。
	bool               m_fsr3FrameGenEnabled = false;
	// UI の Checkbox から立てる。SwapChain の差し替えを伴うため、次フレームの BeginFrame 前に適用する。
	bool               m_fsr3FrameGenApplyRequested = false;
	bool               m_fsr3FrameGenInitFailed = false;
	// このフレームで Upscaler が補間入力を書き出したか。
	bool               m_fsr3FrameGenInputsThisFrame = false;
	// このフレームで SwapChain に補間を要求したか。
	bool               m_fsr3FrameGenActiveThisFrame = false;
	// 検証用: 補間フレームだけを表示する / ティアラインを描く / FFX のデバッグビューを出す。
	bool               m_fsr3FrameGenOnlyInterpolated = false;
	bool               m_fsr3FrameGenDebugTearLines = false;
	bool               m_fsr3FrameGenDebugView = false;
	// エディタ UI 表示中はバックバッファの大半が ImGui になり、3D の MV と画面が一致しないため補間しない。
	bool               m_fsr3FrameGenAllowWithEditorUi = false;
	// UI（ImGui）を描く前のバックバッファのコピー。補間元にし、UI を補間で歪ませないために使う。
	std::string        m_fsr3FrameGenLastError;

	DirectX::XMFLOAT4X4 m_prevViewProj{};

	bool                m_hasPrevViewProj = false;

	const Camera* m_prevActiveCamera = nullptr; // カメラ切り替え検出
	// 同じカメラのままの瞬間移動（カメラカット）検出用。前フレームの位置・向き・縦の視野角。
	bool                m_hasPrevCutCheck = false;
	DirectX::XMFLOAT3   m_prevCutCheckPosition{};
	DirectX::XMFLOAT3   m_prevCutCheckForward{ 0.0f, 0.0f, 1.0f };
	float               m_prevCutCheckFovY = 0.0f;

	uint64_t            m_lastSeenSceneChangeSerial = 0; // Scene切替検出用。切替時にテンポラル履歴を無効化する。

	uint32_t            m_previousPointFogCount = 0;

	bool                m_hasPreviousPointFogCount = false;

	// FSR3 の安定性とディテールを補うテンポラルジッター
	uint32_t            m_jitterIndex = 0;
	DirectX::XMFLOAT2   m_currJitterPixels{ 0.0f, 0.0f };
	DirectX::XMFLOAT2   m_prevJitterPixels{ 0.0f, 0.0f };

	// 描画後にジッターなし投影行列へ戻す。UIピッキングなどのずれを避けるため。
	DirectX::SimpleMath::Matrix m_savedProjNoJitter = DirectX::SimpleMath::Matrix::Identity;
	bool                        m_appliedJitterThisFrame = false;

	// このフレームで FSR3 履歴をリセットするかどうか。前半で決め、後半で使う。
	bool                        m_fsrResetHistoryThisFrame = false;
	// アニメーションする法線・高さUVが存在しても、毎フレーム全画面の履歴を破棄しない。
	// 有効/無効が切り替わった瞬間だけリセットし、通常フレームはTAA/FSRの安定化を維持する。
	bool                        m_resetFsrHistoryOnAnimatedDetail = true;
	bool                        m_hadAnimatedDetailUvLastFrame = false;

	// true の場合、表示デバイスが対応し Windows HDR が有効なときだけ HDR10 出力を使う。
	// false の場合は通常の SDR スワップチェインを使う。内部 HDR レンダーターゲットは有効のまま。
#if defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE
	bool                        m_preferHDR10Output = false;
#else
	bool                        m_preferHDR10Output = true;
#endif

	// SDR / HDR10 の最終出力で共有する露出。
	// ライティングとブルームは Linear HDR のまま維持し、最終トーンマップと出力変換だけに影響する。
	float                       m_finalExposure = 1.0f;

	// 最終カラーグレーディング。これらの値は最終出力パスだけで評価する。
	float                       m_colorGradeContrast = 1.0f;
	float                       m_colorGradeSaturation = 1.0f;
	float                       m_colorGradeTemperature = 0.0f;
	float                       m_colorGradeTint = 0.0f;
	float                       m_colorGradeShadowLift = 0.0f;
	float                       m_colorGradeShadowThreshold = 0.30f;
	DirectX::XMFLOAT3           m_colorGradeLift{ 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT3           m_colorGradeGamma{ 1.0f, 1.0f, 1.0f };
	DirectX::XMFLOAT3           m_colorGradeGain{ 1.0f, 1.0f, 1.0f };
	float                       m_colorGradeLutIntensity = 0.0f;
	char                        m_colorGradeLutPath[RenderConfig::kPathBufferSize] = "Asset/ColorGrading/neutral_lut.png";
	bool                        m_colorGradeLutLoaded = false;

	// 出力ディザの強さ（LSB 単位）。最終出力を 8bit / 10bit へ丸めるときのバンディング対策。
	// 1.0 が標準。0 で無効。
	float                       m_outputDitherStrength = 1.0f;
};
