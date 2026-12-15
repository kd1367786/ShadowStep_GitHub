#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Graphics/Resources/Texture.h"

#include <DirectXMath.h>
#include <SimpleMath.h>
#include <wrl.h>
#include <d3d12.h>
#include <cstdint>

class ENGINECORE_API VolumetricFogShader
{
public:
	struct Settings
	{
		bool  enable = true;
		float density = 0.0105f;
		// 高さでの薄まり方。ステージは高さ 0..35m ほどあるので、0.08 だと上の方で霧がほぼ消えていた。
		float heightFalloff = 0.035f;
		float baseHeight = 0.0f;
		float startDistance = 6.0f;
		float maxDistance = 190.0f;
		float anisotropy = 0.72f;
		float lightIntensity = 1.18f;
		float lightShaftStrength = 1.78f;
		float lightShaftFocus = 26.0f;
		float skyFogAmount = 0.055f;
		float ambientIntensity = 0.055f;
		float shadowStrength = 0.98f;
		float shadowSoftness = 0.78f;
		int   stepCount = 64;
		float renderScale = 0.5f;
		int   debugMode = 0;
		DirectX::XMFLOAT3 albedo = { 0.76f, 0.84f, 0.94f };

		// 霧の濃淡。0 で一様（従来どおり）、1 で濃い所と薄い所がはっきり分かれる。
		// 光の向きに沿った筋もこの量で出るので、0.35 では筋がほとんど読めなかった。平均濃度は変わらない。
		float noiseAmount = 0.55f;
		// 濃淡の模様の細かさ（1/m）。小さいほど大きな塊になる。
		float noiseScale = 0.030f;
		// 霧が風で流れる速さ（m/s）。向きは空の雲と同じ風向き。
		float windSpeed = 0.65f;
		// 点光源・スポットライトが霧を照らす強さ。0 で太陽だけ（従来どおり）。
		float localLightScattering = 0.65f;
		// 後方散乱の割合。太陽を背にした時も霧が平板に見えないようにする。
		float backScatter = 0.14f;
	};

	// 霧を照らす点光源・スポットライト。影は取らない（霧の中の光の広がりだけ）。
	// 8 だった頃は近い順の 8 灯だけが霧を照らし、カメラを動かすと灯りのまわりの光が点いたり消えたりした。
	// シェーダーは 32bit のマスクで扱うので 32 が上限。VolumetricFog_PS.hlsl の kMaxFogLocalLights と合わせる。
	static constexpr int kMaxLocalLights = 32;
	struct LocalLight
	{
		DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
		float range = 0.0f;
		DirectX::XMFLOAT3 radiance{ 0.0f, 0.0f, 0.0f }; // color * intensity
		float spotFalloff = 1.0f;
		DirectX::XMFLOAT3 direction{ 0.0f, -1.0f, 0.0f }; // 光が進む向き
		float spotOuterCos = -1.0f;
		float spotInnerCos = -1.0f;
		int   isSpot = 0;
	};

	// 太陽のグレア（光芒・光条・ゴースト・ベーリンググレア）。SunGlare_PS.hlsl。
	// フォグとは独立して動く（フォグを切っても太陽の眩しさは残る）。
	struct SunGlareSettings
	{
		bool  enable = true;
		float godRayStrength = 0.55f;   // 柱や木の隙間から伸びる光の筋
		float godRayDecay = 0.965f;     // 1 に近いほど筋が長く残る
		float godRayLength = 0.85f;     // 画素から太陽までの何割を辿るか
		float ghostStrength = 1.0f;     // 六角形・円のゴーストと虹色の輪
		float starburstStrength = 1.0f; // 太陽から放射状に伸びる光条
		float glareStrength = 1.0f;     // 太陽を見た時に画面全体が白む量
		float sunRadiusUv = 0.012f;     // 太陽の隠れ具合を調べる範囲（画面の高さに対する比）
	};

	bool Init(ID3D12Device* device);
	void Term();

	bool IsReady() const { return m_rootSig && m_psoIntegrate && m_psoComposite; }
	bool IsSunGlareReady() const { return m_rootSig && m_psoSunGlare; }

	// 現在のシーンカラーへ加算で描く。outputRtv はシーンカラー自身（読み込まないので同じ RT でよい）。
	// sunDirWS はシーンから太陽への向き。master は昼・晴れの度合い（0 で何も描かない）。
	bool DrawSunGlare(
		ID3D12GraphicsCommandList* cmd,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		uint32_t outputW,
		uint32_t outputH,
		const DirectX::XMFLOAT4X4& viewProjTransposed,
		const DirectX::XMFLOAT3& sunDirWS,
		const DirectX::XMFLOAT3& sunColor,
		float master,
		float timeSeconds,
		const SunGlareSettings& settings);

	// Expensive ray-march pass. The target stores float4(inscatter.rgb, transmittance).
	bool DrawIntegrate(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		D3D12_GPU_DESCRIPTOR_HANDLE shadowSrvGpu,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		const DirectX::XMFLOAT4X4& invProjection,
		const DirectX::XMFLOAT4X4& invView,
		const DirectX::XMFLOAT3& cameraPos,
		const DirectX::XMFLOAT3& lightDirWS,
		const DirectX::XMFLOAT3& lightColor,
		const DirectX::XMFLOAT3& ambientColor,
		const DirectX::XMFLOAT4X4 lightViewProj[4],
		const DirectX::XMFLOAT4& cascadeSplits,
		const DirectX::XMFLOAT2& shadowMapSize,
		float shadowBias,
		float shadowDistance,
		float cascadeFade,
		uint32_t sourceW,
		uint32_t sourceH,
		uint32_t renderW,
		uint32_t renderH,
		const Settings& settings,
		const LocalLight* localLights = nullptr,
		int localLightCount = 0,
		float timeSeconds = 0.0f,
		const DirectX::XMFLOAT2& windDir = DirectX::XMFLOAT2(0.85f, 0.30f));

	// Full-resolution depth-aware upsample/composite. The source scene itself is never downscaled.
	bool DrawComposite(
		ID3D12GraphicsCommandList* cmd,
		const Texture* sceneColorTex,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu,
		const Texture* fogRawTex,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		uint32_t outputW,
		uint32_t outputH);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct FogCB
	{
		DirectX::XMFLOAT4X4 InvProjection;
		DirectX::XMFLOAT4X4 InvView;
		DirectX::XMFLOAT4X4 LightViewProj[4];
		DirectX::XMFLOAT4 ScreenSize;
		DirectX::XMFLOAT4 RenderSize;
		DirectX::XMFLOAT4 CameraPos_Start;
		DirectX::XMFLOAT4 LightDir_MaxDist;
		DirectX::XMFLOAT4 LightColor_Int;
		DirectX::XMFLOAT4 AmbientColor_Int;
		DirectX::XMFLOAT4 FogAlbedo_Dens;
		DirectX::XMFLOAT4 Height_Aniso;
		DirectX::XMFLOAT4 ShadowParams0;
		DirectX::XMFLOAT4 ShadowParams1;
		DirectX::XMFLOAT4 CascadeSplits;
		DirectX::XMFLOAT4 DebugMode;
		// x=時間(秒), y=濃淡の量, z=模様の細かさ, w=風の速さ
		DirectX::XMFLOAT4 Noise;
		// xy=風向き(XZ), z=後方散乱の割合, w=予約
		DirectX::XMFLOAT4 Wind_Back;
		// x=ローカルライト数, y=ローカルライトの散乱の強さ, zw=予約
		DirectX::XMFLOAT4 LocalLightParams;
		DirectX::XMFLOAT4 LocalPosRange[kMaxLocalLights];
		DirectX::XMFLOAT4 LocalRadiance[kMaxLocalLights];   // w = spotFalloff
		DirectX::XMFLOAT4 LocalDirOuter[kMaxLocalLights];   // w = spotOuterCos
		DirectX::XMFLOAT4 LocalSpot[kMaxLocalLights];       // x = spotInnerCos, y = isSpot
	};

	struct SunGlareCB
	{
		DirectX::XMFLOAT4X4 ViewProj;
		DirectX::XMFLOAT4 SunDir_Master;
		DirectX::XMFLOAT4 SunColor_Time;
		DirectX::XMFLOAT4 ScreenSize;
		DirectX::XMFLOAT4 Strength;
		DirectX::XMFLOAT4 RayParams;
	};

	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device);

private:
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	ShaderReloadHandle m_shaderReload;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoIntegrate;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoComposite;
	ConstantBuffer<FogCB> m_cb;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoSunGlare;
	ConstantBuffer<SunGlareCB> m_glareCb;
};
