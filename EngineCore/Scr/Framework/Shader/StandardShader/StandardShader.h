#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include <unordered_map>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>
#include <memory>
#include "Framework/Camera/Camera.h"
#include "Framework/Graphics/Geometry/Mesh.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Core/Transform.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Graphics/Device/DescriptorAllocator.h"
#include <DirectXCollision.h>

#include "Framework/Shader/StandardShader/Lit/LitShader.h"
#include "Framework/Shader/StandardShader/Unlit/UnLitShader.h"
#include "Framework/Shader/StandardShader/Shadow/ShadowShader.h"
#include "Framework/Shader/StandardShader/Cartoon/CartoonShader.h"
#include "Framework/Shader/StandardShader/Aura/AuraShader.h"

#include "Framework/Shader/StandardShader/Velocity/VelocityShader.h"

class Mesh;
class Polygon3D;
class ModelWork;
class ModelData;
class TrailPolygon;
class Material;

struct CameraConstantBuffer
{
	DirectX::XMMATRIX view;
	DirectX::XMMATRIX projection;
	DirectX::XMMATRIX inverseProjection;
	DirectX::XMFLOAT3 cameraPosition;
	float             _pad;

	DirectX::XMFLOAT4X4 previousViewProjection;
	DirectX::XMFLOAT2   currentJitterPixels;
	DirectX::XMFLOAT2   previousJitterPixels;
	DirectX::XMFLOAT2   renderSize;
	DirectX::XMFLOAT2   invRenderSize;

	// Mesh Shader の GPU カリング用。
	// world 空間の frustum 6平面。xyz=正規化済み法線, w=距離。
	// HLSL 側では dot(plane.xyz, worldPos) + plane.w >= -radius を inside とする。
	DirectX::XMFLOAT4   frustumPlanes[6];
	// x: 有効フラグ, y: 安全余白, z: HZB オクルージョンカリング有効, w: 予約。
	DirectX::XMFLOAT4   frustumCullParams;

	// HZB を構築したフレーム（＝前フレーム）の ViewProj。転置済み。
	DirectX::XMFLOAT4X4 hzbViewProjection;
	// x: mip 数, y: HZB 幅, z: HZB 高さ, w: 保守マージン倍率。
	DirectX::XMFLOAT4   hzbParams;

	// シースルー（RuntimeSeeThrough）。メインカメラの CB にだけ載せる。
	// seeThrough0: xyz = 透かす中心, w = 強さ / seeThrough1: x = 半径, y = 床の高さ, z = ぼかし, w = 最低アルファ。
	DirectX::XMFLOAT4   seeThrough0;
	DirectX::XMFLOAT4   seeThrough1;
};

struct PointLight
{
	DirectX::XMFLOAT3 position;
	float             range;
	DirectX::XMFLOAT3 color;
	float             intensity;
	float             shadowStrength = 0.0f;
	// ワールド単位のReceiver Bias。
	float             shadowBias = 0.015f;
	int32_t           shadowMapIndex = -1;
	float             shadowNear = 0.10f;
	DirectX::XMFLOAT3 direction{ 0.0f, -1.0f, 0.0f };
	float             spotOuterCos = -1.0f;
	float             spotInnerCos = -1.0f;
	float             spotFalloff = 1.0f;
	int32_t           lightType = 0; // 0=Point, 1=Spot。Directionalはrange<0。
	float             shadowNormalBias = 0.020f;
	float             shadowSoftness = 1.35f;
	float             dangerReadabilityStrength = 0.0f;
	float             shadowReadabilityStrength = 0.0f;
	float             _padding0 = 0.0f;
	DirectX::XMFLOAT3 shadowReadabilityColor{ 0.18f, 0.30f, 0.58f };
	float             _padding1 = 0.0f;
};
static_assert(sizeof(PointLight) == 112, "PointLight must match the HLSL constant-buffer layout.");

// strength >= 0: 発光、strength < 0: 減光。shape=1は同じ円錐設定を使う。
struct LocalEnvironmentZone
{
	DirectX::XMFLOAT3 position;
	float             range;
	DirectX::XMFLOAT3 color;
	float             strength;
	DirectX::XMFLOAT3 direction{ 0.0f, -1.0f, 0.0f };
	float             spotOuterCos = -1.0f;
	float             spotInnerCos = -1.0f;
	float             spotFalloff = 1.0f;
	int32_t           shape = 0; // 0=Sphere, 1=Cone, 2=Box, 3=Cylinder
	float             edgeEmphasis = 0.0f; // >0=境界アウトライン強度, <0=Glow/Aura種別
	float             hazeStrength = 0.0f;  // 判定境界だけに出す立体的なもや
	float             hazeScale = 0.75f;
	float             hazeSpeed = 0.25f;
	float             boundaryWidth = 0.04f;
	DirectX::XMFLOAT3 shapeParams{ 1.0f, 1.0f, 1.0f }; // Sphere:R / Box:half extents / Cylinder:R,halfHeight
	float             edgeSoftness = 0.0f; // 0=完全なくっきり、値が大きいほど外周だけぼかす
	DirectX::XMFLOAT4 worldToLocalX{ 1.0f, 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT4 worldToLocalY{ 0.0f, 1.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT4 worldToLocalZ{ 0.0f, 0.0f, 1.0f, 0.0f };
};
static_assert(sizeof(LocalEnvironmentZone) == 144, "LocalEnvironmentZone must match the HLSL constant-buffer layout.");

// 主平行光 1 + 追加ライト 31。
// 16 だった頃は 1 ステージの灯り（20 個前後）が入りきらず、カメラの距離や向きで枠に入る灯りが入れ替わって
// 点滅して見えた。ステージの灯り（最多 24 個）とゴール演出（最大 6 個）が全部入る数にしてある。
// 増やすほど Lit と DeferredLighting の初回コンパイルが遅くなる（64 で約 2 倍）。
// 変える時は inc_ShaderHeader.hlsli と DeferredShadowSampling.hlsli の MaxLights も同じ値にする。
static const int kMaxLights = 32;
static const int kMaxLocalEnvironmentZones = 32;
static const int kCascadeCount = 4;
static const int kMaxPointShadowLights = 4;
static const int kPointShadowFaceCount = 6;
// 主平行光以外のDirectional Lightが落とす影の本数。
// 主平行光は4枚カスケードを使うが、追加分は1本につき1枚の平行投影影で足りる。
// 既存のカスケード用Texture2DArrayを後ろへ伸ばして使うため、
// 新しいSRVレジスタもDescriptor Tableの変更も不要。
// 1枚あたり shadowWidth x shadowHeight x 4byte を消費する点にだけ注意する。
static const int kMaxExtraDirectionalShadows = 2;
static const int kShadowMapSliceCount = kCascadeCount + kMaxExtraDirectionalShadows;

// タイルベースのライトカリング。画面を格子に分け、マスごとに「届きうるライト」を 1 ビットずつ持つ。
// DeferredLighting はそのマスのビットが立っているライトだけを計算する。1 マス 32bit なので kMaxLights は 32 まで。
// DeferredShadowSampling.hlsli / inc_ShaderHeader.hlsli の LightTileCount* と同じ値にする。
static const int kLightTileCountX = 32;
static const int kLightTileCountY = 18;
static const int kLightTileCount = kLightTileCountX * kLightTileCountY;
static_assert(kMaxLights <= 32, "ライトのタイルマスクは 32bit。");
static_assert(kLightTileCount % 4 == 0, "タイルマスクは uint4 の配列として HLSL へ渡す。");

struct LightConstantBuffer
{
	PointLight        lights[kMaxLights];
	uint32_t          lightTileMasks[kLightTileCount]{};
	// x=ApplyGameLightReadability の対象になるライトのビット, y=影を落とす追加ライトのビット, zw=予約。
	uint32_t          lightTileParams[4]{};
	int               lightCount;          // +4
	DirectX::XMFLOAT3 ambientColor;

	DirectX::XMFLOAT4X4 lightViewProj[kCascadeCount];
	DirectX::XMFLOAT2   shadowMapSize;
	float               shadowBias;
	float               shadowStrength;
	float               shadowSoftness = 1.0f;
	float               emissiveStrength;
	float               shadowDistance = 400;
	float               cascadeLambda;
	float               cascadeFade;
	float               shadowNormalOffset = 0.35f;
	float               shadowPcfRadius = 1.20f;
	float               shadowContactHardening = 0.35f;
	DirectX::XMFLOAT4   cascadeSplits;                 // (s0, s1, s2, s3)
	DirectX::XMFLOAT4   cascadeTexelSize;
	DirectX::XMFLOAT4   shadowContactParams{ 1.0f, 1.18f, 0.66f, 0.070f };
	DirectX::XMFLOAT4   shadowContactParams2{ 150.0f, 0.0f, 0.12f, 0.86f };

	float               iblDiffuseStrength = 0.58f;
	float               iblSpecularStrength = 0.22f;
	float               environmentExposure = 0.90f;
	float               pbrMaxReflectionLod = 5.0f;
	DirectX::XMFLOAT4   environmentGroundColor{ 0.075f, 0.080f, 0.085f, 1.0f };
	DirectX::XMFLOAT4   environmentHorizonColor{ 0.46f, 0.50f, 0.56f, 1.0f };
	DirectX::XMFLOAT4   environmentZenithColor{ 0.24f, 0.34f, 0.48f, 1.0f };

	int                 useIblMaps = 0;
	float               skyboxIntensity = 1.0f;
	float               iblRotationY = 0.0f;
	float               iblPadding = 1.0f; // 実 IBL マップのブレンド率。0=解析的フォールバック、1=読み込み済み cubemap。

	// 動的な Time of Day / Procedural Weather Sky 制御。
	// skySunDirection.xyz はシーンから太陽へ向かう方向。w は外部 HDRI 画像保持率。
	// skySunColor.w は雲量、skyMoonColor.w は雨量として使う。
	// timeOfDayParams は x=有効/ブレンド、y=太陽高度、z=夕焼け係数、w=夜係数。
	DirectX::XMFLOAT4   skySunDirection{ 0.35f, 0.72f, -0.45f, 0.0f };
	DirectX::XMFLOAT4   skySunColor{ 1.0f, 0.92f, 0.78f, 0.0f };
	DirectX::XMFLOAT4   skyMoonColor{ 0.22f, 0.30f, 0.48f, 0.0f };
	DirectX::XMFLOAT4   timeOfDayParams{ 0.0f, 0.72f, 0.0f, 0.0f };
	// x=cloud motion time(sec), y=wind dir x, z=wind dir y, w=wind speed scale.
	DirectX::XMFLOAT4   skyCloudMotion{ 0.0f, 0.85f, 0.30f, 0.010f };

	// Game Light / Shadow Zone の局所的な発光・減光。既存CBの末尾へ追加して従来offsetを維持する。
	LocalEnvironmentZone localEnvironmentZones[kMaxLocalEnvironmentZones]{};
	int                    localEnvironmentZoneCount = 0;
	DirectX::XMFLOAT3      localEnvironmentZonePadding{};

	// x=shadow map size, y=1/size, z=active point shadow count, w=environment shadow readability.
	DirectX::XMFLOAT4      pointShadowParams{};

	// 追加平行光の影。既存offsetを崩さないためCBの末尾へ足す。
	// lights[].shadowMapIndex が 0..kMaxExtraDirectionalShadows-1 のとき、
	// 同じ添字で下の行列と Texture2DArray スライス kCascadeCount + index を指す。
	DirectX::XMFLOAT4X4    extraDirectionalViewProj[kMaxExtraDirectionalShadows]{};
	// x=有効本数, y=1テクセルのワールド長, z=法線オフセット倍率, w=予約。
	DirectX::XMFLOAT4      extraDirectionalShadowParams{};

	// カスケードごとの平行投影の深度レンジ（ワールド長）。
	// shadowBias は正規化深度で指定されるが、上流のキャスターを収めるため
	// このレンジは数百ユニットに広がっている。ワールド換算のバイアス量を
	// 求めるのに使い、影が光の方向へ大きくずれるのを防ぐ。
	DirectX::XMFLOAT4      cascadeDepthRange{ 1.0f, 1.0f, 1.0f, 1.0f };
	// x=ワールド換算での受け側バイアス上限(m)、y/z/w=予約。
	DirectX::XMFLOAT4      shadowBiasWorldLimit{ 0.030f, 0.0f, 0.0f, 0.0f };

	// 宇宙背景。空を大気の空から深宇宙へ寄せる。HLSL側 gSkySpace* と並びを合わせること。
	// x=宇宙へ寄せる量(0で従来の空), y=星雲の濃さ, z=星の密度, w=地平線に残す大気の光。
	DirectX::XMFLOAT4      skySpaceParams{ 0.0f, 1.0f, 1.0f, 0.25f };
	DirectX::XMFLOAT4      skySpaceNebulaColorA{ 0.16f, 0.09f, 0.42f, 1.0f };
	DirectX::XMFLOAT4      skySpaceNebulaColorB{ 0.05f, 0.35f, 0.52f, 1.0f };
	DirectX::XMFLOAT4      skySpaceDeepColor{ 0.005f, 0.006f, 0.018f, 1.0f };
	// 宇宙に浮かぶ天体（輪のある惑星・衛星・遠くの星・流れ星）。HLSL側 gSkySpaceBodies と並びを合わせること。
	// x=天体の時計（ゲーム内の時刻を積算した時間。早送り・巻き戻しで進み・戻る）, y=天体の量(0で出さない),
	// z=見た目の種類（0,1,2 = ワールドごとの配色と配置）, w=予約。
	DirectX::XMFLOAT4      skySpaceBodies{ 0.0f, 1.0f, 0.0f, 0.0f };

};

struct ObjectConstantBuffer
{
	DirectX::XMFLOAT4X4 world;
	DirectX::XMFLOAT4   color;      // rgb=色、a=アルファ。
	int                 useTexture; // 1=テクスチャ使用、0=未使用。
	float               _pad[3];    // 16byte アライン用。
};


static const int MaxBones = 300;
struct BoneConstantBuffer
{
	DirectX::XMFLOAT4X4 bones[MaxBones * 2];

};

class ENGINECORE_API StandardShader
{
public:
	StandardShader();
	~StandardShader();

	bool Init();
	void Term();

	enum class ShadingMode { Lit, UnLit, Emit, Cartoon };

	// 内部描画パス種別。IsVelocityPass() などの軽量な判定用に公開する。
	enum class PassType : uint32_t {
		LitOpaque, LitTrail,
		UnlitOpaque, UnlitTrail,
		EmitOpaque, EmitTrail,
		CartoonOpaque, CartoonTrail,
		EditorOutline,
		// モデルの形に沿って光る縁（cmp_ModelAura）。不透明の後にadditiveで重ねる。
		Aura,
		// 「透明」指定の Lit マテリアル（ガラス等）。不透明を全部描き終えた後に、
		// 深度書き込みなしの実アルファブレンドで、裏面→表面の順に重ねる。
		LitGlass,
		Velocity,
		Shadow,
	};

	// Mesh Shader 診断用の描画パス。
	// ImGui / ログでは、この単位で Candidate / Eligible / Dispatch / Fallback を集計する。
	enum class MeshShaderPass : uint32_t {
		Lit,
		Shadow,
		ContactDepth,
		Velocity,
		Unlit,
		Cartoon,
		BrightMask,
		Count,
	};

	struct MeshShaderPassStats
	{
		uint32_t candidateBatches = 0;
		uint32_t eligibleBatches = 0;
		uint32_t dispatches = 0;
		uint32_t fallbackBatches = 0;
		uint64_t meshletGroups = 0;
		uint64_t instances = 0;
		uint64_t triangles = 0;
		std::string lastFallbackReason = "-";
	};

	struct MeshShaderLodStats
	{
		// モデル切替LODの診断。
		// 選ばれたLODのModelData/ModelWorkが既存のMesh Shader経路へ渡されるため、
		// LOD0/1/2ごとのmeshlet数・triangle数とfallbackを同じImGui上で追える。
		uint32_t selectedLod = 0;
		uint32_t lodDrawCount[3] = {};
		uint64_t meshletGroupsPerLod[3] = {};
		uint64_t trianglesPerLod[3] = {};
		uint32_t forcedMode = UINT32_MAX; // UINT32_MAX = Auto。
		float shadowLodBias = 0.0f;
		float switchDistance[3] = { 0.0f, 25.0f, 60.0f };
		float transitionHysteresis = 4.0f;
		std::string lastSelection = "LOD0 base model";
	};

	struct ShadowMeshShaderDiagnostics
	{
		bool usesLightFrustumCulling = false;
		bool cascadeMatricesUpdated = false;
		uint32_t cascadeDrawCount[kCascadeCount] = {};
		uint64_t cascadeMeshletGroups[kCascadeCount] = {};
		uint64_t cascadeTriangles[kCascadeCount] = {};
		float cascadeSplits[kCascadeCount] = {};
		float cascadeTexelSize[kCascadeCount] = {};
		std::string lastStatus = "not rendered";
	};

	struct VelocityMeshShaderDiagnostics
	{
		bool hasPrevViewProj = false;
		bool renderSizeValid = false;
		bool jitterValid = false;
		uint32_t candidateInstances = 0;
		uint32_t missingPrevWorldInstances = 0;
		uint32_t meshShaderDispatches = 0;
		uint32_t indexedFallbacks = 0;
		std::string lastStatus = "not rendered";
	};

	static constexpr size_t kMeshShaderPassCount = static_cast<size_t>(MeshShaderPass::Count);
	static constexpr size_t MeshShaderPassIndex(MeshShaderPass pass) { return static_cast<size_t>(pass); }
	void UseLit() { m_mode = ShadingMode::Lit; }
	void UseUnLit() { m_mode = ShadingMode::UnLit; }
	void UseEmit() { m_mode = ShadingMode::Emit; }
	void UseCartoon() { m_mode = ShadingMode::Cartoon; }
	// 旧APIのtypo互換。
	void UsetEmit() { UseEmit(); }

	// 描画開始 / 終了 API。
	void Begin();          // 現在モードの PSO で描画を開始する。
	void End();

	// 呼び出し側の判定補助（Velocity パス中の重い処理スキップなど）。
	bool IsVelocityPass() const { return m_currentPass == PassType::Velocity; }
	bool IsShadowPass() const { return m_currentPass == PassType::Shadow; }
	// normal / height の UV がアニメーションすると、テンポラルアップスケーラで陰影がにじみやすい。
	// このフラグは現在フレームのインスタンス登録時に集計する。
	bool HasAnimatedDetailUvThisFrame() const { return m_hasAnimatedDetailUvThisFrame; }
	bool HasObjectVelocityCandidateThisFrame() const { return m_hasObjectVelocityCandidateThisFrame; }
	void ResetObjectVelocityCandidateThisFrame() { m_hasObjectVelocityCandidateThisFrame = false; }

	// 拡縮演出やカメラ向き追従など、見た目だけ動くEntity用の一時描画設定。
	// suppressVelocity=true ならVelocityパスへ出さず、prevWorld差分による重い経路を止める。
	// suppressDxrRegistration=true ならLit/Cartoon等の通常描画時でもDXR/TLAS登録へ流さない。
	void PushDrawStateOverride(bool suppressVelocity, bool suppressDxrRegistration)
	{
		if (suppressVelocity) ++m_suppressVelocityDepth;
		if (suppressDxrRegistration) ++m_suppressDxrRegistrationDepth;
	}

	void PopDrawStateOverride(bool suppressVelocity, bool suppressDxrRegistration)
	{
		if (suppressVelocity && m_suppressVelocityDepth > 0) --m_suppressVelocityDepth;
		if (suppressDxrRegistration && m_suppressDxrRegistrationDepth > 0) --m_suppressDxrRegistrationDepth;
	}

	// Stage View等、選択中だけ3D最前面へ描画したいEntity用。
	// Unlitの通常描画から分離し、End()の最後でDepth TestなしPSOを使って重ねる。
	void PushForegroundDraw() { ++m_foregroundDrawDepth; }
	void PopForegroundDraw() { if (m_foregroundDrawDepth > 0) --m_foregroundDrawDepth; }

	// --- HZB オクルージョンカリング ---
	// HZB 本体は Application 側が持つ。ここには「前フレームに作った HZB」と
	// それを作ったときの ViewProj を渡す。Meshlet 単位の遮蔽判定に使う。
	// hzbResource が null か enable=false のときは自動的に無効化される。
	// 実際に深度を描いたときの ViewProj（ジッター込み）。HZB 構築時に記録しておく用。
	bool GetSceneViewProjRaw(DirectX::XMMATRIX& outViewProj) const;
	// 今のカメラとライトから lightTileMasks を作り直して CB へ送る。DeferredLighting の直前に 1 回呼ぶ。
	void UpdateLightTileMasks();

	void SetHzbOcclusion(
		ID3D12Resource* hzbResource,
		uint32_t hzbWidth,
		uint32_t hzbHeight,
		uint32_t hzbMipCount,
		const DirectX::XMMATRIX& hzbViewProj,
		bool enable,
		float conservativeScale = 1.15f);
	bool IsHzbOcclusionActive() const { return m_hzbCullingEnabled; }

	void SetMeshShaderEnabled(bool enabled) { m_litShader.SetMeshShaderEnabled(enabled); }
	bool IsMeshShaderEnabled() const { return m_litShader.IsMeshShaderEnabled(); }
	bool IsMeshShaderSupported() const { return m_litShader.IsMeshShaderSupported(); }
	bool IsMeshShaderReady() const { return m_litShader.CanUseMeshShader() || m_unlitShader.CanUseMeshShader() || m_cartoonShader.CanUseMeshShader() || m_shadowShader.CanUseMeshShader() || m_velocityShader.CanUseMeshShader(); }
	// 旧表示向け。Lit の詳細状態だけを返す。全 pass は GetMeshShaderDiagnostics() を使う。
	const std::string& GetMeshShaderStatus() const { return m_litShader.GetMeshShaderStatus(); }
	std::string GetMeshShaderStatus(MeshShaderPass pass) const;
	std::string GetMeshShaderDiagnostics() const;
	static const char* GetMeshShaderPassName(MeshShaderPass pass);
	bool WasBuiltWithMeshShaderApi() const { return m_litShader.WasBuiltWithMeshShaderApi(); }
	bool WasBuiltWithDxcApi() const { return m_litShader.WasBuiltWithDxcApi(); }
	int GetMeshShaderBuildAgilitySdkVersion() const { return m_litShader.GetMeshShaderBuildAgilitySdkVersion(); }
	bool IsMeshShaderDxcFound() const { return m_litShader.IsMeshShaderDxcFound(); }
	const std::string& GetMeshShaderDxcPath() const { return m_litShader.GetMeshShaderDxcPath(); }
	int GetMeshShaderTierValue() const { return m_litShader.GetMeshShaderTierValue(); }
	const std::string& GetMeshShaderTierName() const { return m_litShader.GetMeshShaderTierName(); }
	bool IsLitMeshPsoReady() const { return m_litShader.IsLitMeshPsoReady(); }
	bool IsUnlitMeshPsoReady() const { return m_unlitShader.IsMeshOpaquePsoReady(); }
	bool IsCartoonMeshPsoReady() const { return m_cartoonShader.IsMeshPsoReady(); }
	bool IsBrightMaskMeshPsoReady() const { return m_unlitShader.IsMeshBrightMaskPsoReady(); }
	bool IsShadowMeshPsoReady() const { return IsShadowMeshDepthOnlyPsoReady() || IsShadowMeshAlphaClipPsoReady(); }
	bool IsContactDepthMeshPsoReady() const { return IsShadowMeshSceneDepthOnlyPsoReady() || IsShadowMeshSceneDepthAlphaClipPsoReady(); }
	bool IsShadowMeshDepthOnlyPsoReady() const { return m_shadowShader.IsMeshDepthOnlyPsoReady(); }
	bool IsShadowMeshAlphaClipPsoReady() const { return m_shadowShader.IsMeshAlphaClipPsoReady(); }
	bool IsShadowMeshSceneDepthOnlyPsoReady() const { return m_shadowShader.IsMeshSceneDepthOnlyPsoReady(); }
	bool IsShadowMeshSceneDepthAlphaClipPsoReady() const { return m_shadowShader.IsMeshSceneDepthAlphaClipPsoReady(); }
	bool IsVelocityMeshPsoReady() const { return m_velocityShader.IsMeshPsoReady(); }
	bool IsMeshShaderCommandList6AvailableLastFrame() const { return m_meshShaderCommandList6AvailableLastFrame; }
	MeshShaderSelectionSettings GetMeshShaderSelectionSettings() const { return Mesh::GetMeshShaderSelectionSettings(); }
	void SetMeshShaderSelectionSettings(const MeshShaderSelectionSettings& settings) { Mesh::SetMeshShaderSelectionSettings(settings); }

	// Mesh Shader が実際に使われたか確認するための直近フレーム統計。
	bool IsMeshShaderUsedLastFrame() const { return m_meshShaderUsedLastFrame; }
	uint32_t GetMeshShaderCandidateBatchesLastFrame() const { return m_meshShaderCandidateBatchesLastFrame; }
	uint32_t GetMeshShaderEligibleBatchesLastFrame() const { return m_meshShaderEligibleBatchesLastFrame; }
	uint32_t GetMeshShaderDispatchesLastFrame() const { return m_meshShaderDispatchesLastFrame; }
	uint32_t GetMeshShaderFallbackBatchesLastFrame() const { return m_meshShaderFallbackBatchesLastFrame; }
	uint64_t GetMeshShaderDispatchedMeshletGroupsLastFrame() const { return m_meshShaderDispatchedMeshletGroupsLastFrame; }
	uint64_t GetMeshShaderDispatchedInstancesLastFrame() const { return m_meshShaderDispatchedInstancesLastFrame; }
	uint64_t GetMeshShaderSubmittedTrianglesLastFrame() const { return m_meshShaderSubmittedTrianglesLastFrame; }
	uint32_t GetVelocityMeshShaderCandidateBatchesLastPass() const { return m_velocityMeshShaderCandidateBatchesLastPass; }
	uint32_t GetVelocityMeshShaderEligibleBatchesLastPass() const { return m_velocityMeshShaderEligibleBatchesLastPass; }
	uint32_t GetVelocityMeshShaderDispatchesLastPass() const { return m_velocityMeshShaderDispatchesLastPass; }
	uint32_t GetVelocityMeshShaderFallbackBatchesLastPass() const { return m_velocityMeshShaderFallbackBatchesLastPass; }
	const std::string& GetVelocityMeshShaderLastFallbackReason() const { return m_velocityMeshShaderLastFallbackReason; }
	const MeshShaderPassStats& GetMeshShaderPassStats(MeshShaderPass pass) const { return m_meshShaderPassStats[MeshShaderPassIndex(pass)]; }
	const MeshShaderLodStats& GetMeshShaderLodStats() const { return m_meshShaderLodStats; }
	bool TryGetSceneCameraPosition(DirectX::XMFLOAT3& outPosition) const;
	void SetMeshShaderLodSelectionForNextDraw(
		uint32_t selectedLod,
		uint32_t forcedMode,
		float shadowLodBias,
		const float switchDistance[3],
		float transitionHysteresis,
		const char* selectionNote);
	void ClearMeshShaderLodSelectionForNextDraw();
	const ShadowMeshShaderDiagnostics& GetShadowMeshShaderDiagnostics() const { return m_shadowMeshShaderDiagnostics; }
	const VelocityMeshShaderDiagnostics& GetVelocityMeshShaderDiagnostics() const { return m_velocityMeshShaderDiagnostics; }
	bool IsMeshShaderPassPsoReady(MeshShaderPass pass) const;
	const std::string& GetMeshShaderLastFrameLog() const { return m_meshShaderLastFrameLog; }
	const std::string& GetMeshShaderLastFallbackReason() const { return m_meshShaderLastFallbackReason; }
	void SetMeshShaderLogEnabled(bool enabled) { m_meshShaderLogEnabled = enabled; }
	bool IsMeshShaderLogEnabled() const { return m_meshShaderLogEnabled; }
	void ForceMeshShaderLogNextFrame() { m_meshShaderForceLogNextFrame = true; }

	void BeginLit();
	void EndLit();

	void BeginUnlit();
	void EndUnlit();

	void BeginCartoon();
	void EndCartoon();

	void BeginShadow();
	void EndShadow();

	// --- 明るさ抽出 / Bloom 用マスク描画 ---
	void BeginBrightScope();
	void EndBrightScope();

	// Editor-only selection silhouette. DrawModel/DrawMesh calls made inside
	// this scope are queued into a dedicated depth-tested outline pass.
	void BeginEditorOutlineScope(const DirectX::XMFLOAT4& color);
	void EndEditorOutlineScope();
	bool IsEditorOutlineScopeActive() const { return m_editorOutlineScopeDepth > 0; }

	// モデルの形に沿って光る縁（オーラ）。
	// このスコープ中の DrawModel / DrawMesh は専用の additive パスへ回り、
	// 頂点を法線方向へ少し押し出したうえで、視線と面の角度から縁だけを光らせる。
	// 元モデルの描画とは独立しているので、影だけのオブジェクトのように
	// 本体を描いていないモデルにも掛けられる。
	struct AuraParams
	{
		DirectX::XMFLOAT3 color{ 0.35f, 0.75f, 1.0f };
		float intensity = 1.0f;
		// 法線方向への押し出し量(m)。0なら本体の縁だけが光る。
		float thickness = 0.02f;
		// 縁の鋭さ。大きいほど輪郭近くだけが光る。
		float rimPower = 2.6f;
		// 面の正面側にも残す最低の明るさ。0で完全に輪郭だけ。
		float rimFloor = 0.0f;
		// 脈打ち。
		float pulseHz = 0.6f;
		float pulseDepth = 0.35f;
		// ワールドYに沿って流れる帯。
		float flowSpeed = 0.9f;
		float flowScale = 1.6f;
		float flowStrength = 0.35f;
		// カメラ距離での消え方。end <= start なら距離フェードなし。
		float fadeStartDistance = 0.0f;
		float fadeEndDistance = 0.0f;
		// このオブジェクト固有の経過時間(秒)。呼び出し側が進める。
		float timeSeconds = 0.0f;
		// 壁の向こうでも見せる。ジャンプ先の誘導などで使う。
		bool throughWall = false;
		// ブルームにも乗せる。
		bool bloom = true;
	};
	void BeginAuraScope(const AuraParams& params);
	void EndAuraScope();
	bool IsAuraScopeActive() const { return m_auraScopeDepth > 0; }

	// ノイズ状に崩れて消える／現れるディゾルブ。
	// このスコープ中の DrawModel / DrawMesh は、通常のパスのまま画素を clip で抜き、消える境界を光らせる。
	// 軸フェードと同じく不透明パスのままなので、Lit の遅延G-Bufferでも Unlit / Cartoon / Shadow でも同じように効く。
	struct DissolveParams
	{
		// 0 で全部見える、1 で全部消える。0 以下なら何もしない。
		float amount = 0.0f;
		// 光る縁の幅（閾値の単位。0.02〜0.2 程度）。
		float edgeWidth = 0.08f;
		// 上下方向の混ぜ具合。0 でノイズだけ、1 で上下の順番だけ。
		float sweepWeight = 0.5f;
		// 消える向き。+1 で下から、-1 で上から、0 で向きなし。
		// 2 でフェード（ノイズも縁も使わず、全体を均一に薄める）。
		float sweepDirection = 0.0f;
		// 縁の発光色と強さ。HDR で渡すとブルームにも乗る。
		DirectX::XMFLOAT3 edgeColor{ 0.45f, 0.85f, 1.0f };
		float edgeIntensity = 4.0f;
		// 縁の手前を焦がす強さ(0..1)。
		float charStrength = 0.6f;
		// 上下方向の範囲（ワールドY）。名前は互換のため Local のまま。
		// シェーダーは頂点のワールドの高さをこの範囲で 0..1 にする。
		float sweepLocalMin = 0.0f;
		float sweepLocalMax = 1.8f;
		// ノイズの細かさ（1/ローカル単位）。
		float noiseScale = 6.0f;
		// ノイズを流すための経過時間(秒)。呼び出し側が進める。
		float timeSeconds = 0.0f;
	};
	void BeginDissolveScope(const DissolveParams& params);
	void EndDissolveScope();
	bool IsDissolveScopeActive() const { return m_dissolveScopeDepth > 0; }
	void SetBrightMaskTargets(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv);
	void ClearBrightMaskTargets();


	// シーンをまたいだ descriptor 蓄積を避けるため、Material SRV table / cache をリセットする。
	// GPU が idle のタイミングで呼ぶ（例: シーン切り替え直後の WaitForGpu() 後）。
	void ResetMaterialTables();

	// ECSの揺れメッシュ用。頂点シェーダーで使う1インスタンス分の変形パラメータ。
	void SetMeshDeformParams(
		const DirectX::XMFLOAT4& deform0,
		const DirectX::XMFLOAT4& deform1,
		const DirectX::XMFLOAT4& deform2,
		const DirectX::XMFLOAT4& deform3 = DirectX::XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f),
		const DirectX::XMFLOAT4& deform4 = DirectX::XMFLOAT4(0.18f, 0.02f, 0.35f, 0.0f),
		const DirectX::XMFLOAT4& deform5 = DirectX::XMFLOAT4(0.0f, 24.0f, 72.0f, 0.035f),
		const DirectX::XMFLOAT4& windMask = DirectX::XMFLOAT4(0.0f, 0.0f, 1.35f, 1.0f),
		int deformTargetPart = -1,
		uint64_t deformTargetPartMask = (std::numeric_limits<uint64_t>::max)());
	void ClearMeshDeformParams();
	// 次から積む描画に付ける「同じ状態の物の中での描く順番」（小さい順に描く。0 = 指定なし）。
	// 草のように重なりの多い物を手前から順に描き、深度テストで奥の画素を早く捨てるのに使う。
	void SetDrawOrderHint(uint32_t hint) { m_currDrawOrderHint = hint; }
	// 次から積む Lit 不透明の描画が「alpha clip もディザも使わない」と宣言する。
	// 宣言した物は [earlydepthstencil] 付きの PSO でほかの不透明物の後に描くので、
	// 隠れた画素のピクセルシェーダーが走らない（通常の Lit PS は clip を含むため Early-Z が効かない）。
	// テクスチャ・ディゾルブ・軸フェードを使う描画には効かない（安全側で通常の PSO に戻す）。
	void SetEarlyDepthOpaqueHint(bool enabled) { m_currEarlyDepthOpaque = enabled; }
	// Mesh 直接描画（主に GameObject 用）。
	void DrawMesh(
		const Mesh* mesh,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color,
		const Texture* texture,
		const Texture* normalTexture = nullptr,
		const Texture* heightTexture = nullptr,
		const Material* material = nullptr);

	// TGA flipbook / VFX billboard 用の軽量な透明クアッド描画。
	// UV領域は ObjectData の textureUvTransform で切り替えるため、フレームごとのMesh再生成は行わない。
	void DrawVfxFlipbook(
		const Polygon3D& polygon,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color,
		const DirectX::XMFLOAT2& uvScale,
		const DirectX::XMFLOAT2& uvOffset,
		bool alphaFromLuminance,
		int effectShaderMode = 0,
		float effectShaderStrength = 1.0f,
		float effectShaderParam0 = 3.0f,
		float effectShaderParam1 = 1.0f,
		const DirectX::XMFLOAT4& effectShaderColor = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f));

	// ModelWork 描画（旧 DX11 版 DrawModel 相当）。
	void DrawModel(
		const ModelWork& model,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color);

	// Velocity パス / テンポラルアップスケール用に prevWorld を明示する版。
	void DrawModel(
		const ModelWork& model,
		const DirectX::XMMATRIX& world,
		const DirectX::XMMATRIX& prevWorld,
		const DirectX::XMFLOAT4& color);

	void DrawModel(
		const ModelData& model,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color);

	// Velocity パス / テンポラルアップスケール用に prevWorld を明示する版。
	void DrawModel(
		const ModelData& model,
		const DirectX::XMMATRIX& world,
		const DirectX::XMMATRIX& prevWorld,
		const DirectX::XMFLOAT4& color);


	// 同一 ModelData を大量配置するときの一括登録API。
	// 呼び出し側はローカル配置行列を渡すだけで、チャンクカリング・reserve・DXR登録抑制は shader 側で行う。
	void DrawModelInstances(
		const ModelData& model,
		const DirectX::XMMATRIX& rootWorld,
		const DirectX::XMFLOAT4X4* localWorlds,
		uint32_t instanceCount,
		const DirectX::XMFLOAT4& color);

	void DrawModelInstances(
		const ModelData& model,
		const DirectX::XMMATRIX& rootWorld,
		const DirectX::XMMATRIX& prevRootWorld,
		const DirectX::XMFLOAT4X4* localWorlds,
		uint32_t instanceCount,
		const DirectX::XMFLOAT4& color);

	// ModelBatchPlacement の全配置配列 + 可視rangeを渡す版。
	// partLocal * instanceLocal * rootWorld の結果を配置変更時だけ構築し、
	// Shadow/Lit/Velocityと次フレームで共有する。
	void DrawModelInstances(
		const ModelData& model,
		const DirectX::XMMATRIX& rootWorld,
		const DirectX::XMMATRIX& prevRootWorld,
		const DirectX::XMFLOAT4X4* localWorlds,
		uint32_t localWorldCount,
		uint32_t firstInstance,
		uint32_t instanceCount,
		const DirectX::XMFLOAT4& color,
		uint64_t placementRevision = 0u);

	void DrawPolygon(const Polygon3D& polygon,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color);


	void DrawPolygon(const Polygon3D& polygon,
		const DirectX::XMMATRIX& world,
		const DirectX::XMMATRIX& prevWorld,
		const DirectX::XMFLOAT4& color);

	// UnLit の VFX エフェクトモード付きで描く。
	// effectParams/effectColor はそのまま ObjectData.pbrExtra0 / pbrExtra1 へ入り、
	// UnLit_PS の ApplyVfxEffectShader が受け取る。
	// effectParams.x はモード番号（100 + mode）。
	void DrawPolygonWithVfxEffect(const Polygon3D& polygon,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color,
		const DirectX::XMFLOAT4& effectParams,
		const DirectX::XMFLOAT4& effectColor);

	// 半透明（アルファブレンド・深度書き込みなし・両面）で描く。
	// 色のアルファでフェードさせたい板ポリ・箱（鎖の箱など）用。
	// 不透明パスではアルファ0.5で切り抜かれるためフェードが効かず、
	// 深度プリパスにも入って接触影だけが残る。
	void DrawPolygonTranslucent(const Polygon3D& polygon,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color);

	void DrawPolygon(const TrailPolygon& trail,
		const Transform& transform,
		const DirectX::XMFLOAT4& color);

	void DrawPolygon(const TrailPolygon& trail,
		const DirectX::XMMATRIX& world,
		const DirectX::XMFLOAT4& color);

	void DrawPolygon(const Polygon3D& polygon,
		const Transform& transform,
		const DirectX::XMFLOAT4& color);



	void BeginVelocity(const DirectX::XMFLOAT4X4& prevViewProjT,
		const DirectX::XMFLOAT2& currJitterPx,
		const DirectX::XMFLOAT2& prevJitterPx,
		UINT renderWidth,
		UINT renderHeight);
	void EndVelocity();

	void DrawMesh(const Mesh& mesh,
		const DirectX::XMFLOAT4X4& world,
		const DirectX::XMFLOAT4X4& prevWorld,
		const Material& mat);

	void DrawModel(const ModelWork& model,
		const DirectX::XMFLOAT4X4& world,
		const DirectX::XMFLOAT4X4& prevWorld,
		const DirectX::XMFLOAT4& color);


	LightConstantBuffer& GetLightData() { return m_lightData; }
	const LightConstantBuffer& GetLightData() const { return m_lightData; }
	D3D12_GPU_DESCRIPTOR_HANDLE GetShadowMapSrvGpuHandle() const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetPointShadowMapSrvGpuHandle() const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetIrradianceMapSrvGpuHandle() const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetPrefilteredEnvMapSrvGpuHandle() const;
	D3D12_GPU_DESCRIPTOR_HANDLE GetBrdfLutSrvGpuHandle() const;

	void SetCamera(const Camera& cam);

	void SetOutputTargets(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv);
	void SetOutputTargets(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv, uint32_t width, uint32_t height);
	void SetGBufferTargets(D3D12_CPU_DESCRIPTOR_HANDLE normalRoughnessRtv,
		D3D12_CPU_DESCRIPTOR_HANDLE materialRtv,
		D3D12_CPU_DESCRIPTOR_HANDLE emissiveRtv,
		D3D12_CPU_DESCRIPTOR_HANDLE albedoRtv,
		D3D12_CPU_DESCRIPTOR_HANDLE pbrExtraRtv);
	void ClearGBufferTargets();
	void SetDeferredGeometryPassEnabled(bool enabled);
	void RenderForwardAfterDeferred();
	D3D12_GPU_VIRTUAL_ADDRESS GetSceneCameraCbGpuAddress() const;
	D3D12_GPU_VIRTUAL_ADDRESS GetLightCbGpuAddress() const;

	void ClearOutputTargets();
	void SetTemporalJitterPixels(const DirectX::XMFLOAT2& currJitterPx, const DirectX::XMFLOAT2& prevJitterPx);
	void SetShadowStrength(float s);
	void SetShadowSoftness(float softness);
	void SetShadowBias(float b);
	// 受け側バイアスのワールド換算での上限(m)。
	// shadowBias は正規化深度で指定されるが、カスケードの深度レンジは
	// 上流のキャスターを収めるため数百ユニットに広がっている。そのままだと
	// 0.0005 程度でも 0.1m 近いワールドバイアスになり、影が光の方向へずれて
	// オブジェクトから離れて見える。ここで実バイアス量に上限を掛ける。
	void SetShadowBiasWorldLimit(float meters);
	void SetShadowDistance(float d);
	void SetShadowNormalOffset(float offset);
	void SetShadowPcfRadius(float radius);
	void SetShadowContactHardening(float value);
	void SetContactShadowSettings(bool enabled, float strength, float rayLength, float thickness, float fadeDistance, int debugMode, float indirectStrength, float contrast);
	void SetCascadeLambda(float lambda);
	void SetCascadeFade(float fade);

	void SetDrawDistance(float d);
	void SetShadowCasterDistance(float d);
	// 大量配置オブジェクト側で DrawModel を呼ぶ前に使える軽量カリング補助。
	// 例: obj_Instan のようなグリッド配置は、ここで先に落とすと CPU / DXR / MeshShader の全負荷を減らせる。
	bool IsWorldSphereVisible(const DirectX::XMFLOAT3& worldCenter, float worldRadius);
	bool IsModelVisible(const ModelData& model, const DirectX::XMMATRIX& world);
	bool IsModelVisible(const ModelData& model, const DirectX::XMFLOAT4X4& world);

	void SetReceiveShadowStrength(float strength);
	void SetReceiveShadowSoftness(float softness);

	void SetAmbient(float a);
	void SetDirectionalIntensity(float i);
	void SetDirectionalLight(const DirectX::XMFLOAT3& directionLightToScene, const DirectX::XMFLOAT3& color, float intensity);
	// 0..1.5。夕方を中心に、直射面と太陽影の色・明度を分離してゲーム上の影を読みやすくする。
	void SetEnvironmentShadowReadability(float strength);
	void SetEnvironmentShadowOutline(float strength, float width, float darkness);
	// Slot 0 の環境平行光を保持したまま、ECS等から追加ライトを毎フレーム差し替える。
	// PointLight::range < 0 は追加平行光、range >= 0 はポイントライトとして扱う。
	void SetAdditionalLights(const PointLight* lights, int count);
	void ClearAdditionalLights();
	// Game Light / Shadow Zone が周囲の表面へ与える、法線非依存の発光・減光Zone。
	void SetLocalEnvironmentZones(const LocalEnvironmentZone* zones, int count);
	void ClearLocalEnvironmentZones();
	void SetTimeOfDaySky(const DirectX::XMFLOAT3& sunDirectionSceneToSun,
		const DirectX::XMFLOAT3& sunColor,
		const DirectX::XMFLOAT3& moonColor,
		float enableBlend,
		float sunHeight,
		float sunsetFactor,
		float nightFactor,
		float preserveExternalHdriImage = 0.0f,
		float cloudiness = 0.0f,
		float rain = 0.0f,
		float cloudMotionTimeSec = 0.0f,
		const DirectX::XMFLOAT2& cloudWindDirection = DirectX::XMFLOAT2(0.85f, 0.30f),
		float cloudWindSpeedScale = 0.010f);
	// 宇宙背景。amount=0 で従来の空のまま、1 で完全な深宇宙。
	// 太陽・月・時刻の扱いは変えない。空の見た目だけを差し替える。
	void SetSpaceSky(float amount,
		float nebulaStrength,
		float starDensity,
		float horizonGlow,
		const DirectX::XMFLOAT3& nebulaColorA,
		const DirectX::XMFLOAT3& nebulaColorB,
		const DirectX::XMFLOAT3& deepColor);
	// 宇宙背景の色を、ゲーム側の演出から一時的に差し替える（例: ステージセレクトで選んだステージの色へ寄せる）。
	// weight=0 で無効、1 で完全に差し替え。SetSpaceSky() に渡された値をこの色へ寄せてから使う。
	// 毎フレーム SetSpaceSky() を呼ぶ側（環境設定）を変えずに済むよう、静的な状態として持つ。
	static void SetSpaceSkyOverride(float weight,
		const DirectX::XMFLOAT3& nebulaColorA,
		const DirectX::XMFLOAT3& nebulaColorB,
		const DirectX::XMFLOAT3& deepColor,
		float nebulaStrength,
		float starDensity);
	static void ClearSpaceSkyOverride();
	// 宇宙の天体。celestialHours はゲーム内時刻を積算した時間（時刻の外部制御で進み・戻る）。
	void SetSpaceSkyBodies(float amount, int variant, float celestialHours);
	// 地平線より下の空を、上の空の鏡写しにする（ウユニ塩湖のような鏡の地面）。0=無効、1=最大。
	// ゲーム側が毎フレーム呼ぶ間だけ効く（呼ばれなくなると 0.3 秒で無効へ戻る）。gSkySpaceBodies.w で渡す。
	static void SetSkyMirror(float amount);
	void SetPbrIblStrength(float diffuseStrength, float specularStrength, float exposure = 1.0f);
	void SetPbrEnvironmentColors(const DirectX::XMFLOAT3& ground, const DirectX::XMFLOAT3& horizon, const DirectX::XMFLOAT3& zenith);
	void SetSkyboxIntensity(float intensity);
	void SetIblRotationY(float radians);
	void SetIblMapBlend(float blend);
	void SetSkyboxEnabled(bool enabled) { m_skyboxEnabled = enabled; }

	struct HdriSource
	{
		std::string pathUtf8;
		uint32_t width = 0;
		uint32_t height = 0;
		std::vector<float> rgba32f;

		float medianLuminance = 0.18f;
		float p95Luminance = 1.0f;
		float sunKneeLuminance = 3.0f;
		float sunLimitLuminance = 8.0f;
		float maxLuminance = 1.0f;
		bool valid = false;
	};

	bool LoadHdriEnvironment(const std::string& pathUtf8);
	bool BeginLoadHdriEnvironmentAsync(const std::string& pathUtf8);
	void UpdateHdriEnvironmentAsync();
	bool IsHdriEnvironmentLoading() const;
	void ClearHdriEnvironment();
	bool HasExternalHdriEnvironment() const { return m_hdri.valid; }
	const std::string& GetExternalHdriPath() const { return m_hdri.pathUtf8; }
	const std::string& GetLastHdriStatus() const { return m_lastHdriStatus; }
	bool RebuildRealIblResources();
	bool IsRealIblReady() const { return m_ibl.valid; }

	bool GetOutputTargets(D3D12_CPU_DESCRIPTOR_HANDLE& rtv, D3D12_CPU_DESCRIPTOR_HANDLE& dsv) const
	{
		if (!m_hasOutputTargets) return false;
		rtv = m_outputRtv;
		dsv = m_outputDsv;
		return (rtv.ptr != 0);
	}

	void GetOutputSize(uint32_t& outW, uint32_t& outH) const { outW = m_outputWidth; outH = m_outputHeight; }

	void SetBrightEmissiveAdd(float value)
	{
		m_brightEmissiveAdd = value;
	}
	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	// ------------------------------
// フレームごとのSRVヒープ（テクスチャ + シャドウ参照用）。
// ------------------------------
	static constexpr uint32_t kFrameCount = Dx12Device::GetFrameCount();
	static constexpr uint32_t kBoneCBPerFrame = 256;
	uint32_t m_boneCbCursor = 0;

	// モデルごとにアップロード済みのボーン行列の枠。Begin() で毎フレーム空にする。
	std::unordered_map<const ModelData*, uint32_t> m_bonePalettePerModelData;
	std::unordered_map<const ModelWork*, uint32_t> m_bonePalettePerModelWork;

	struct ModelDataStaticCache
	{
		size_t nodeCount = 0;
		std::vector<DirectX::XMMATRIX> absWorld;
		std::vector<DirectX::XMMATRIX> prevAbsWorld;
		bool hasPrevAbsWorld = false;
		std::vector<uint8_t> state;
		std::vector<int> stack;                 // 再利用する走査スタック。
		uint32_t lastFrame = 0;                 // 1フレームに1回だけ再計算する。
	};
	std::unordered_map<const ModelData*, ModelDataStaticCache> m_modelDataStaticCache;

	PassType m_currentPass = PassType::LitOpaque;


	// パススコープスタック（BeginShadow / EndShadow の状態漏れを防ぐ）。
	static constexpr uint32_t kPassStackMax = 8;
	PassType m_passStack[kPassStackMax]{};
	uint32_t m_passStackDepth = 0;
	// 影描画方針: PassType::Shadow のバッチだけを shadow map へ描画する。
	struct ObjectDataGPU
	{
		DirectX::XMFLOAT4X4 world;

		// rgb=色、a=アルファ。
		DirectX::XMFLOAT4   color;

		DirectX::XMFLOAT3   emissive;
		float               metallic;

		float               roughness;
		UINT                useTexture;
		UINT                isSkinned;
		UINT                pad[1]{};

		// 影受けパラメータ（受け側のみ）。
		float               shadowReceiveStrength = 1.0f;
		float               shadowSoftness = 1.0f;
		UINT                useNormalMap = 0;
		UINT                useHeightMap = 0;

		float               pomHeightScale = 0.015f;
		float               pomMinLayers = 8.0f;
		float               pomMaxLayers = 24.0f;
		float               pomMaxTexCoordOffset = 0.01f;
		float               normalMapStrength = 1.0f;
		UINT                detailUvMode = 0;
		UINT                detailUvClampToEdge = 0;
		// 既存のpad枠を流用し、ObjectDataGPUのstrideを変えずにUV向き + タイル回数を格納する。
		// bit0..1=向き, bit2=repeat, bit3..9=repeatX-1, bit10..16=repeatY-1, bit17=左右反転, bit18=上下反転。
		UINT                textureUvFlags = 0;

		DirectX::XMFLOAT4   textureUvTransform{ 1.0f, 1.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   detailUvTransform{ 1.0f, 1.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   detailUvAnimation{ 0.0f, 0.0f, 0.0f, 0.0f };

		UINT                useMetallicRoughnessMap = 0;
		UINT                useOcclusionMap = 0;
		UINT                useEmissiveMap = 0;
		UINT                pbrFlagsPad = 0;

		// GBuffer / deferred lighting 用の拡張 PBR パラメータ。
		DirectX::XMFLOAT4   pbrExtra0{ 1.5f, 1.0f, 1.0f, 0.0f };
		// x=transmission、y=water opacity、z=water tint strength、w=water material mask。
		DirectX::XMFLOAT4   pbrExtra1{ 0.0f, 1.0f, 0.0f, 0.0f };

		// x=有効, y=モード, z=振幅, w=周波数。
		DirectX::XMFLOAT4   meshDeform0{ 0.0f, 0.0f, 0.0f, 0.0f };
		// x=速度, y=現在時間, z=前回時間, w=位相。
		DirectX::XMFLOAT4   meshDeform1{ 0.0f, 0.0f, 0.0f, 0.0f };
		// xz=ローカルXZ方向, y=風の強さ補正, w=波法線反映量。
		DirectX::XMFLOAT4   meshDeform2{ 1.0f, 1.0f, 0.0f, 0.0f };
		// x=風の高さ軸(0:X,1:Y,2:Z), y=根元座標, z=1/高さ, w=マスクカーブ。
		DirectX::XMFLOAT4   meshDeform3{ 1.0f, 0.0f, 1.0f, 1.35f };
		// x=葉の根元側の最低揺れ量, y=完全固定する根元幅, z=位置ベクトル揺れの混合量, w=reserved。
		DirectX::XMFLOAT4   meshDeform4{ 0.18f, 0.02f, 0.35f, 0.0f };
		// x=水面キラキラ強度, y=キラキラのワールドスケール, z=ハイライトの鋭さ, w=水面反射用Roughness上限。
		DirectX::XMFLOAT4   meshDeform5{ 0.0f, 24.0f, 72.0f, 0.035f };

		// 軸フェード。HLSL側 ObjectData と並びを合わせること。
		// x=軸種別(0=無効/1=LocalX/2=LocalY/3=LocalZ/4=WorldY/5=CameraDistance)
		// y=開始, z=終了, w=カーブ。
		DirectX::XMFLOAT4   axisFade{ 0.0f, 0.0f, 0.0f, 1.0f };
		// x=最低アルファ。
		DirectX::XMFLOAT4   axisFadeExtra{ 0.0f, 0.0f, 0.0f, 0.0f };

		// オーラ。HLSL側 ObjectData と並びを合わせること。
		// aura0: x=有効, y=押し出し量(m), z=縁の鋭さ, w=強さ。
		// aura1: xyz=色, w=経過時間(秒)。
		// aura2: x=脈打ちHz, y=脈打ちの深さ, z=帯の速さ(m/s), w=帯の細かさ(1/m)。
		// aura3: x=距離フェード開始, y=距離フェード終了, z=帯の強さ, w=縁の最低値。
		DirectX::XMFLOAT4   aura0{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   aura1{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   aura2{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   aura3{ 0.0f, 0.0f, 0.0f, 0.0f };

		// ディゾルブ。HLSL側 ObjectData と並びを合わせること。
		// dissolve0: x=進行度(0以下で無効), y=縁の幅, z=方向の混ぜ具合, w=消える向き(+1下から/-1上から/0なし)。
		// dissolve1: xyz=縁の発光色(強さ込み), w=焦げの強さ。
		// dissolve2: x=方向の下端(ローカルY), y=上端, z=ノイズの細かさ, w=経過時間(秒)。
		DirectX::XMFLOAT4   dissolve0{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   dissolve1{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   dissolve2{ 0.0f, 0.0f, 0.0f, 0.0f };

		DirectX::XMFLOAT4X4 prevWorld;

	};

	// 1インスタンス分の描画要求。
	struct PendingInstance
	{
		const Mesh* mesh;
		DirectX::XMFLOAT4X4 world;
		DirectX::XMFLOAT4X4 prevWorld;
		DirectX::XMFLOAT4   color;
		const Texture* texture;
		const Texture* normalTexture = nullptr;
		const Texture* heightTexture = nullptr;
		const Texture* metallicRoughnessTexture = nullptr;
		const Texture* occlusionTexture = nullptr;
		const Texture* emissiveTexture = nullptr;
		bool                useParallaxOcclusion = false;
		float               pomHeightScale = 0.015f;
		float               pomMinLayers = 8.0f;
		float               pomMaxLayers = 24.0f;
		float               pomMaxTexCoordOffset = 0.01f;
		float               normalMapStrength = 1.0f;
		DirectX::XMFLOAT2   detailUvScale{ 1.0f, 1.0f };
		DirectX::XMFLOAT2   detailUvOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT2   detailUvScrollSpeed{ 0.0f, 0.0f };
		DirectX::XMFLOAT2   textureUvScale{ 1.0f, 1.0f };
		DirectX::XMFLOAT2   textureUvOffset{ 0.0f, 0.0f };
		float               textureUvRotationRad = 0.0f;
		bool                textureUvFlipX = false;
		bool                textureUvFlipY = false;
		bool                textureUvRepeatEnabled = false;
		UINT                textureUvRepeatX = 1u;
		UINT                textureUvRepeatY = 1u;
		float               baseTextureBrightness = 1.0f;
		UINT                detailUvMode = 0;
		bool                detailUvClampToEdge = false;
		bool                useTexture;
			bool                alphaFromLuminance = false;
		bool                isSkinned;
		bool                needsVelocity = false; // true のときだけ Velocity パスで MV RT へ書き込む。
			bool                skipContactShadowDepthPrepass = false; // 動的変形面は Contact Shadow 用の深度上書きから外す。

		uint32_t            boneIdx = UINT32_MAX; // インスタンス単位のボーンパレットスロット（スキンありのみ）。
		// 旧コメントを整理済み。
		float               metallic;
		float               roughness;
		DirectX::XMFLOAT3   emissive;
		float               ior = 1.5f;
		float               specularStrength = 1.0f;
		float               aoStrength = 1.0f;
		float               clearcoat = 0.0f;
		float               transmission = 0.0f;
		float               waterOpacity = 1.0f;
		float               waterTintStrength = 0.0f;
		float               waterMaterialMask = 0.0f;

		// インスタンス単位の影受け調整。
		float               shadowReceiveStrength = 1.0f;
		float               shadowSoftness = 1.0f;

		DirectX::XMFLOAT4   meshDeform0{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   meshDeform1{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   meshDeform2{ 1.0f, 1.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   meshDeform3{ 1.0f, 0.0f, 1.0f, 1.35f };
		DirectX::XMFLOAT4   meshDeform4{ 0.18f, 0.02f, 0.35f, 0.0f };
		DirectX::XMFLOAT4   meshDeform5{ 0.0f, 24.0f, 72.0f, 0.035f };
		// 軸フェード。マテリアルから積む。
		DirectX::XMFLOAT4   axisFade{ 0.0f, 0.0f, 0.0f, 1.0f };
		DirectX::XMFLOAT4   axisFadeExtra{ 0.0f, 0.0f, 0.0f, 0.0f };
		// オーラ。BeginAuraScope 中の描画だけが値を持つ。
		DirectX::XMFLOAT4   aura0{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   aura1{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   aura2{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   aura3{ 0.0f, 0.0f, 0.0f, 0.0f };
		// ディゾルブ。BeginDissolveScope 中の描画だけが値を持つ。
		DirectX::XMFLOAT4   dissolve0{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   dissolve1{ 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4   dissolve2{ 0.0f, 0.0f, 0.0f, 0.0f };
		int                 partIndex = -1;

		bool                isTrail = false;   // Trail 描画かどうか。
		// アルファをカットアウトではなくブレンドとして扱う。
		// シェーダーへは useTexture=2 として渡り、0.5でのclipを飛ばす。
		bool                alphaBlend = false;
		bool                isBright = false; // BeginBright / EndBright のマスク出力用。
		bool                forceForeground = false; // Depth Testなしで3D最前面へ描画。Unlit Opaque専用。
		PassType            pass = PassType::LitOpaque; // 使用する描画パス。
		uint32_t            drawOrderHint = 0;       // 同じ状態の物の中での描く順番（SetDrawOrderHint）。
		bool                earlyDepthOpaque = false; // Early-Z 専用 PSO で描く（SetEarlyDepthOpaqueHint）。

		uint32_t            selectedLod = 0;
		uint32_t            forcedLod = UINT32_MAX;
		float               shadowLodBias = 0.0f;
		float               lodSwitchDistance[3] = { 0.0f, 25.0f, 60.0f };
		float               lodHysteresis = 4.0f;
		std::string         lodSelectionNote = "LOD0 base model";

	};

	float m_currShadowReceiveStrength = 1.0f;
	float m_currShadowSoftness = 1.0f;

	DirectX::XMFLOAT4 m_currMeshDeform0{ 0.0f, 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT4 m_currMeshDeform1{ 0.0f, 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT4 m_currMeshDeform2{ 1.0f, 1.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT4 m_currMeshDeform3{ 0.0f, 1.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT4 m_currMeshDeform4{ 0.18f, 0.02f, 0.35f, 0.0f };
	DirectX::XMFLOAT4 m_currMeshDeform5{ 0.0f, 24.0f, 72.0f, 0.035f };
	DirectX::XMFLOAT4 m_currMeshDeformWindMask{ 0.0f, 0.0f, 1.35f, 1.0f };
	int m_currMeshDeformTargetPart = -1;
	uint64_t m_currMeshDeformTargetPartMask = (std::numeric_limits<uint64_t>::max)();
	uint32_t m_currDrawOrderHint = 0;
	bool m_currEarlyDepthOpaque = false;
	void ApplyCurrentMeshDeform(PendingInstance& inst) const;
	void ApplyDrawHints(PendingInstance& inst) const;
	void ApplyEditorOutlineOverride(PendingInstance& inst) const;
	void ApplyAuraOverride(PendingInstance& inst) const;
	void ApplyDissolveOverride(PendingInstance& inst) const;

	// マテリアルが半透明指定なら、アルファブレンドのTrailパスへ回す。
	// PendingInstance がprivateなので、クラスのメンバとして持つ。
	static void ApplyMaterialTransparency(
		PendingInstance& inst,
		const Material& material,
		PassType currentPass);
	bool IsCurrentMeshDeformReflectionReceiverOnly() const;
	bool CurrentMeshDeformNeedsVelocity() const;

	// インスタンシング用バッチ。
	struct Batch
	{
		const Mesh* mesh = nullptr;
		const Texture* texture = nullptr;
		const Texture* normalTexture = nullptr;
		const Texture* heightTexture = nullptr;
		const Texture* metallicRoughnessTexture = nullptr;
		const Texture* occlusionTexture = nullptr;
		const Texture* emissiveTexture = nullptr;
		bool           useParallaxOcclusion = false;
		float          pomHeightScale = 0.015f;
		float          pomMinLayers = 8.0f;
		float          pomMaxLayers = 24.0f;
		float          pomMaxTexCoordOffset = 0.01f;
		float          normalMapStrength = 1.0f;
		UINT           baseIndex = 0;
		UINT           instanceNum = 0;
		bool           isTrail = false;        // Trail 描画かどうか。
		bool           alphaBlend = false;     // アルファをカットアウトでなくブレンドで扱う。
		bool           isBright = false;   // BeginBright / EndBright 用。
		bool           skipContactShadowDepthPrepass = false; // Contact Shadow 深度プリパス対象外。
		bool           forceRegularDraw = false; // 動的変形など、通常Indexed Drawを必要とするバッチ。
		bool           forceForeground = false; // Depth Testなしで3D最前面へ描画。
		bool           earlyDepthOpaque = false; // Early-Z 専用 PSO で描く（clip を使わない不透明物）。
		PassType       pass = PassType::LitOpaque;      // 使用する描画パス。
		bool isSkinned = false;
		uint32_t       boneIdx = UINT32_MAX;
		uint32_t       selectedLod = 0;
		uint32_t       forcedLod = UINT32_MAX;
		float          shadowLodBias = 0.0f;
		float          lodSwitchDistance[3] = { 0.0f, 25.0f, 60.0f };
		float          lodHysteresis = 4.0f;
		std::string    lodSelectionNote = "LOD0 base model";

		// End() 内で最初に bind したときに解決したマテリアル表。
		// 同じバッチを Shadow カスケード x4 / Depth / GBuffer ... と何度も bind するので、
		// 毎回 12 要素のキーを組んでハッシュ検索しないようにフレーム内でだけ覚えておく。
		mutable D3D12_GPU_DESCRIPTOR_HANDLE cachedMaterialTable{};
		mutable bool   materialTableCached = false;
	};

	struct DirectBatch
	{
		Batch batch;
		UINT objectStart = 0;
		UINT objectCount = 0;
	};

	struct DirectTransformPair
	{
		DirectX::XMFLOAT4X4 world{};
		DirectX::XMFLOAT4X4 prevWorld{};
		bool valid = false;
	};

	struct DirectTransformCacheEntry
	{
		const ModelData* model = nullptr;
		const DirectX::XMFLOAT4X4* localWorlds = nullptr;
		uint32_t localWorldCount = 0;
		uint32_t partIndex = 0;
		uint64_t placementRevision = 0u;
		DirectX::XMFLOAT4X4 rootWorld{};
		DirectX::XMFLOAT4X4 prevRootWorld{};
		DirectX::XMFLOAT4X4 partLocal{};
		DirectX::XMFLOAT4X4 prevPartLocal{};
		std::vector<DirectTransformPair> transforms;
		uint64_t transformBuildSerial = 0u;
		bool allTransformsValid = false;

		// Static direct batches reuse the full GPU object record across Shadow/Lit passes.
		// Dynamic deform/material constants invalidate this cache automatically through template comparison.
		ObjectDataGPU objectTemplate{};
		bool hasObjectTemplate = false;
		uint64_t objectDataTransformBuildSerial = 0u;
		std::vector<ObjectDataGPU> objectData;
	};

	struct DirectTransformCacheKey
	{
		const ModelData* model = nullptr;
		const DirectX::XMFLOAT4X4* localWorlds = nullptr;
		uint32_t localWorldCount = 0;
		uint32_t partIndex = 0;

		bool operator==(const DirectTransformCacheKey& rhs) const noexcept
		{
			return model == rhs.model &&
				localWorlds == rhs.localWorlds &&
				localWorldCount == rhs.localWorldCount &&
				partIndex == rhs.partIndex;
		}
	};

	struct DirectTransformCacheKeyHash
	{
		size_t operator()(const DirectTransformCacheKey& key) const noexcept
		{
			size_t h = std::hash<const ModelData*>{}(key.model);
			auto mix = [&](size_t value)
			{
				h ^= value + static_cast<size_t>(0x9e3779b97f4a7c15ull) + (h << 6u) + (h >> 2u);
			};
			mix(std::hash<const DirectX::XMFLOAT4X4*>{}(key.localWorlds));
			mix(std::hash<uint32_t>{}(key.localWorldCount));
			mix(std::hash<uint32_t>{}(key.partIndex));
			return h;
		}
	};

	std::vector<DirectTransformCacheEntry> m_directTransformCache;
	std::unordered_map<DirectTransformCacheKey, size_t, DirectTransformCacheKeyHash> m_directTransformCacheLookup;

	std::vector<PendingInstance> m_pending;
	std::vector<DirectBatch>     m_directBatches;    // 大量配置専用。PendingInstance の分類・ソート経路を通さない。
	std::vector<ObjectDataGPU>   m_directObjectData; // direct batch の ObjectData を連続保持して、batchごとの小さいvector確保を避ける。
	// Direct batchのCPU ObjectData構築用scratch。PPL workerがchunk単位で別領域へ書く。
	// 毎Drawでvectorを確保し直さずcapacityを再利用する。
	std::vector<ObjectDataGPU>   m_directBuildScratch;
	std::vector<uint32_t>        m_directBuildChunkCounts;
	std::vector<Batch>           m_batches;
	std::vector<ObjectDataGPU>   m_objectData;
	bool                         m_hasAnimatedDetailUvThisFrame = false;
	bool                         m_hasObjectVelocityCandidateThisFrame = false;

	void BeginMeshShaderFrameStats();
	void AddMeshShaderCandidate(MeshShaderPass pass);
	void AddMeshShaderEligible(MeshShaderPass pass);
	void ApplyCurrentMeshShaderLodSelection(PendingInstance& inst) const;
	void AddMeshShaderLodCandidate(MeshShaderPass pass, const Mesh& mesh, UINT instanceCount);
	void AddMeshShaderLodCandidate(
		MeshShaderPass pass,
		const Mesh& mesh,
		UINT instanceCount,
		uint32_t selectedLod,
		uint32_t forcedMode,
		float shadowLodBias,
		const float switchDistance[3],
		float transitionHysteresis,
		const std::string& selectionNote);
	void AddMeshShaderDispatchStats(MeshShaderPass pass, const Mesh& mesh, UINT instanceCount);
	void AddMeshShaderDispatchStats(MeshShaderPass pass, const Mesh& mesh, UINT instanceCount, uint32_t meshletLodLevel);
	void AddMeshShaderFallback(MeshShaderPass pass, const char* reason);
	void AddMeshShaderDispatchStats(const Mesh& mesh, UINT instanceCount) { AddMeshShaderDispatchStats(MeshShaderPass::Lit, mesh, instanceCount); }
	void AddMeshShaderFallback(const char* reason) { AddMeshShaderFallback(MeshShaderPass::Lit, reason); }
	void ResetVelocityMeshShaderPassStats();
	void AddVelocityMeshShaderFallback(const char* reason);
	void EmitMeshShaderFrameLog(bool force = false);
	void ResolveMeshShaderActiveState(const char*& outActive, const char*& outReason) const;
	void AppendMeshShaderDetailLog(std::string& log) const;
	std::string BuildMeshShaderLogStateKey(const char* activeText, const char* activeReason, const MeshShaderSelectionSettings& meshPolicy) const;

	// true でも毎フレームは出さず、起動直後 / 状態変化 / Log Now の時だけ出す。
	bool     m_meshShaderLogEnabled = true;
	bool     m_meshShaderForceLogNextFrame = false;
	bool     m_meshShaderUsedLastFrame = false;
	bool     m_meshShaderCommandList6AvailableLastFrame = false;
	uint64_t m_meshShaderFrameIndex = 0;
	uint64_t m_meshShaderLastOutputFrame = 0;
	uint32_t m_meshShaderCandidateBatchesLastFrame = 0;
	uint32_t m_meshShaderEligibleBatchesLastFrame = 0;
	uint32_t m_meshShaderDispatchesLastFrame = 0;
	uint32_t m_meshShaderFallbackBatchesLastFrame = 0;
	uint64_t m_meshShaderDispatchedMeshletGroupsLastFrame = 0;
	uint64_t m_meshShaderDispatchedInstancesLastFrame = 0;
	uint64_t m_meshShaderSubmittedTrianglesLastFrame = 0;
	std::string m_meshShaderLastFallbackReason = "-";
	std::array<MeshShaderPassStats, kMeshShaderPassCount> m_meshShaderPassStats{};
	MeshShaderLodStats m_meshShaderLodStats{};
	// lastSelection 文字列を最後に組み立てたときの (pass, note)。
	// 同じ内容なら毎バッチ文字列を連結し直さない（診断表示専用の値なので結果は変わらない）。
	int         m_lodSelectionTextPass = -1;
	std::string m_lodSelectionTextNote;
	uint32_t m_activeMeshShaderLod = 0;
	uint32_t m_activeMeshShaderForcedLod = UINT32_MAX;
	float m_activeMeshShaderShadowLodBias = 0.0f;
	float m_activeMeshShaderLodSwitchDistance[3] = { 0.0f, 25.0f, 60.0f };
	float m_activeMeshShaderLodHysteresis = 4.0f;
	std::string m_activeMeshShaderLodSelectionNote = "LOD0 base model";
	ShadowMeshShaderDiagnostics m_shadowMeshShaderDiagnostics{};
	VelocityMeshShaderDiagnostics m_velocityMeshShaderDiagnostics{};
	uint32_t m_velocityMeshShaderCandidateBatchesLastPass = 0;
	uint32_t m_velocityMeshShaderEligibleBatchesLastPass = 0;
	uint32_t m_velocityMeshShaderDispatchesLastPass = 0;
	uint32_t m_velocityMeshShaderFallbackBatchesLastPass = 0;
	std::string m_velocityMeshShaderLastFallbackReason = "-";
	std::string m_meshShaderLastFrameLog = "[MeshShader] no frame rendered yet.";
	std::string m_meshShaderLastOutputState;

	// 大量インスタンスを持つオブジェクトで大きな再確保が起きないようにする reserve 目安。
	// 例: obj_instan / ModelBatchRenderer を実行中に生成した場合。
	size_t m_reserveHintPending = 4096;
	size_t m_reserveHintObjectData = 4096;
	size_t m_reserveHintDirectBatches = 256;
	size_t m_reserveHintDirectObjectData = 4096;

	// 安全対策: CPU メモリ増加や GPU TDR を避けるため、1フレームの登録数に上限を設ける。
	// 負荷テスト用オブジェクト（例: obj_Instan）を大量生成したときの保険。
	static constexpr size_t kMaxPendingInstancesPerFrame = 200000;

	size_t  m_droppedPendingThisFrame = 0;
	uint32_t m_dropWarnCooldown = 0;
	float m_detailTextureTimeSec = 0.0f;
	void TrackAnimatedDetailUv(const PendingInstance& inst);

	// StructuredBuffer 用GPUバッファ。
	Microsoft::WRL::ComPtr<ID3D12Resource> m_objectBuffer[kFrameCount];
	UINT m_objectBufferSize[kFrameCount] = {};
	UINT m_objectDataCountThisFrame[kFrameCount] = {}; // このフレームで offset 0 からアップロードした ObjectDataGPU 数。
	// ObjectData upload buffer を描画中に作り直した時、古いResourceを即解放すると
	// GPU側がまだ参照中のフレームでドライバ待ちになり、エラーなしの固まりに見えることがある。
	// 同じframe indexが戻ってくるまで退避して、実行中の大量描画・カメラ向き変更時の停止を避ける。
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_retiredObjectBuffers[kFrameCount];

	void* m_objectMapped[kFrameCount] = {};

	// Cache: Texture* から descriptor table handle への対応（m_materialHeap 内を指す）。
	// 遅延構築し、shader の寿命中は保持する（Texture は長寿命前提）。
	// 注意: Texture を頻繁に破棄 / 再作成する場合は、eviction 方針を追加する。
	// 多くの学習用エンジンでは未対応のままにしがち。
	// 実体は上の m_materialTableCache にある。
	ConstantBuffer<CameraConstantBuffer> m_cbCamera;
	ConstantBuffer<LightConstantBuffer>  m_cbLight;
	ConstantBuffer<BoneConstantBuffer> m_cbBones;

	LightConstantBuffer m_lightData{};

	ComPtr<ID3D12RootSignature> m_rootSignature;
	ShaderReloadHandle m_shaderReload;
	ComPtr<ID3D12PipelineState> m_pipelineState;

	ComPtr<ID3D12PipelineState> m_pipelineStateTrail; // Trail 用 PSO。



	ShadingMode m_mode = ShadingMode::Lit;
	LitShader m_litShader;
	UnLitShader m_unlitShader;
	CartoonShader m_cartoonShader;
	AuraShader m_auraShader;
	ShadowShader m_shadowShader;


	Microsoft::WRL::ComPtr<ID3D12Resource> m_shadowMap;
	// Compute からも読めるように、読み取り系をまとめた状態で保持する。
	// ゲームプレイの日向判定(ShadowQueryPass)が同じシャドウマップを引くため。
	D3D12_RESOURCE_STATES m_shadowMapState =
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_shadowDsvHeap;
	// 先頭 kCascadeCount 枚が主平行光のカスケード、残りが追加平行光の影。
	D3D12_CPU_DESCRIPTOR_HANDLE m_shadowDsv[kShadowMapSliceCount]{};
	UINT m_shadowSrvIndex = UINT32_MAX;

	// 6 faces per light. The SRV is a TextureCubeArray used by forward/deferred lighting.
	Microsoft::WRL::ComPtr<ID3D12Resource> m_pointShadowMap;
	D3D12_RESOURCE_STATES m_pointShadowMapState =
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_pointShadowDsvHeap;
	D3D12_CPU_DESCRIPTOR_HANDLE m_pointShadowDsv[kMaxPointShadowLights * kPointShadowFaceCount]{};
	UINT m_pointShadowSrvIndex = UINT32_MAX;
	uint32_t m_pointShadowSize = 1024;

	uint32_t m_shadowWidth = 4096;
	uint32_t m_shadowHeight = 4096;

	float m_shadowDistance = 400.0f;
	float m_drawDistance = 0.0f;
	float m_shadowCasterDistance = 0.0f;
	float m_cascadeLambda = 0.7f;
	float m_cascadeFade = 5.0f;

	DirectX::XMFLOAT4X4 m_shadowViewRaw[kCascadeCount]{};
	DirectX::XMFLOAT4X4 m_shadowProjRaw[kCascadeCount]{};
	DirectX::XMFLOAT3   m_shadowLightPos[kCascadeCount]{};

	// 追加平行光の影。lights[] のうち range<0 かつ shadowStrength>0 のものへ順に割り当てる。
	DirectX::XMFLOAT4X4 m_extraDirShadowViewRaw[kMaxExtraDirectionalShadows]{};
	DirectX::XMFLOAT4X4 m_extraDirShadowProjRaw[kMaxExtraDirectionalShadows]{};
	DirectX::XMFLOAT3   m_extraDirShadowLightPos[kMaxExtraDirectionalShadows]{};
	int                 m_extraDirShadowCount = 0;
	// 直前のフレームで実際に描いたスライス。追加平行光を使わないシーンで、
	// 空のスライスを毎フレームクリアし続けないための記録。
	bool                m_extraDirShadowSliceUsed[kMaxExtraDirectionalShadows]{};

	static constexpr uint32_t kCameraCBSlotsPerFrame =
		1 + kCascadeCount + kMaxExtraDirectionalShadows + kMaxPointShadowLights * kPointShadowFaceCount;
	uint32_t CameraCBIndex(uint32_t frame, uint32_t slot) const { return frame * kCameraCBSlotsPerFrame + slot; }

	struct MaterialTableHeap
	{
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
		UINT incSize = 0;
		UINT capacity = 0;
		UINT cursor = 0;

		// 毎フレーム作り直さない固定スロット（HZB など）はヒープ先頭に予約し、
		// Rewind() ではそこまでしか巻き戻さない。
		UINT reservedCount = 0;

		bool Init(ID3D12Device* dev, UINT descriptorCount);
		void Reset() { heap.Reset(); incSize = capacity = cursor = reservedCount = 0; }
		void Rewind() { cursor = reservedCount; }
		ID3D12DescriptorHeap* GetHeap() const { return heap.Get(); }

		D3D12_CPU_DESCRIPTOR_HANDLE AllocateCpu(UINT count);
		// Init 直後に呼ぶ想定。確保した分は Rewind() で解放されなくなる。
		D3D12_CPU_DESCRIPTOR_HANDLE AllocateReservedCpu(UINT count);
		D3D12_GPU_DESCRIPTOR_HANDLE CpuToGpu(D3D12_CPU_DESCRIPTOR_HANDLE cpu) const;
	};

	MaterialTableHeap m_materialHeap;

	// --- HZB オクルージョンカリング ---
	// SRV は m_materialHeap の予約スロットに作る。StandardShader は
	// 常にこのヒープをバインドするため、gSrvAllocator 側の handle は直接使えない。
	static constexpr UINT kRootParamHzbTable = 11;
	D3D12_CPU_DESCRIPTOR_HANDLE m_hzbSrvCpu{};
	D3D12_GPU_DESCRIPTOR_HANDLE m_hzbSrvGpu{};
	ID3D12Resource*             m_hzbResource = nullptr;
	uint32_t                    m_hzbMipCount = 0;
	DirectX::XMFLOAT4X4         m_hzbViewProjT{};
	DirectX::XMFLOAT4           m_hzbParams{ 0.0f, 0.0f, 0.0f, 1.0f };
	bool                        m_hzbCullingEnabled = false;

	// HZB SRV（無効時は null descriptor）を予約スロットへ作り直す。
	void RefreshHzbDescriptor();
	// ルートシグネチャ設定後 / ヒープ切り替え後に呼ぶ。どちらもテーブルを無効化するため。
	void BindHzbTable(ID3D12GraphicsCommandList* cmd) const;
	// シーン用 CameraCB に HZB カリングのパラメータを載せる。
	void ApplyHzbCullingConstants(CameraConstantBuffer& camera) const;
	// シーン用 CameraCB にシースルー（RuntimeSeeThrough）のパラメータを載せる。
	void ApplySeeThroughConstants(CameraConstantBuffer& camera) const;
	// カメラとプレイヤーの間にある不透明メッシュへシースルーの印（軸フェードのモード6）を付ける。
	void ApplySeeThroughToPending();

	// ---- DrawModel / DrawMesh の共通処理 ----

	// モデルのパーツを描画待ちへ積む時の、パーツ共通の値。
	struct ModelPartDrawParams
	{
		DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
		uint32_t boneIdx = UINT32_MAX;
		float receiveShadowStrength = 1.0f;
		float receiveShadowSoftness = 1.0f;
		const std::vector<DirectX::XMFLOAT4X4>* dxrSkinMatrices = nullptr;
	};
	void FillMaterialParams(PendingInstance& inst, const Material& mat);
	void ApplyBaseTextureBrightness(PendingInstance& inst);
	bool ComputeNeedsVelocity(const PendingInstance& inst);
	bool ShouldRegisterDxr();
	// 変形/上書き → カリング → DXR 登録 → m_pending へ積む。DXR 登録の中身は呼び出し側が渡す。
	template <class RegisterDxr>
	void SubmitPendingInstance(PendingInstance& inst, RegisterDxr&& registerDxr);
	// 1フレームの上限内で積めるパーツ数を返し、m_pending の容量を確保する。
	size_t ReservePendingForParts(size_t partCount);
	// パーツの色・テクスチャ・材質パラメータを描画待ちへ詰める (テクスチャ明るさとエミッシブ加算まで)。
	template <class MeshPartT>
	void FillPartMaterial(PendingInstance& inst, const MeshPartT& part, const DirectX::XMFLOAT4& color);
	template <class MeshPartT>
	void SubmitModelPart(const MeshPartT& part, int partIndex,
		DirectX::FXMMATRIX world, DirectX::CXMMATRIX prevWorld, const ModelPartDrawParams& params);
	uint32_t AllocateBonePalette(const BoneConstantBuffer& bones);
	uint32_t AcquireBonePalette(const ModelWork& model);
	uint32_t AcquireBonePalette(const ModelData& model, const ModelDataStaticCache& cache);
	ModelDataStaticCache& UpdateModelDataNodeCache(const ModelData& model);

	// DrawModelInstances (大量配置 fast path) の段階。
	struct DirectInstanceSource
	{
		const ModelData* model = nullptr;
		const DirectX::XMFLOAT4X4* localWorlds = nullptr;
		uint32_t localWorldCount = 0;
		uint64_t placementRevision = 0u;
		DirectX::XMMATRIX rootWorld{};
		DirectX::XMMATRIX prevRootWorld{};
		DirectX::XMFLOAT4X4 rootWorldF{};
		DirectX::XMFLOAT4X4 prevRootWorldF{};
	};
	DirectTransformCacheEntry& FindOrCreateDirectTransformCache(const DirectTransformCacheKey& key);
	DirectTransformCacheEntry& UpdateDirectTransformCache(const DirectInstanceSource& source, uint32_t partIndex, DirectX::FXMMATRIX partLocal, DirectX::CXMMATRIX prevPartLocal);
	static Batch MakeDirectBatchState(const PendingInstance& proto);
	ObjectDataGPU MakeDirectObjectTemplate(const PendingInstance& proto) const;
	void UpdateDirectObjectCache(DirectTransformCacheEntry& cache, const ObjectDataGPU& objectTemplate, uint32_t localWorldCount);
	uint32_t AppendDirectObjects(const DirectTransformCacheEntry& cache, uint32_t firstInstance, uint32_t count);

	// ---- End() / RenderForwardAfterDeferred() を構成する処理 ----

	// Mesh Shader と従来描画の振り分け方。パスごとに PSO の準備状況や対象が違うため呼び出し側で指定する。
	struct MeshDrawOptions
	{
		MeshShaderPass diagPass = MeshShaderPass::Lit;
		bool psoReady = false;
		bool allowBright = true;
		// 影/深度用: base texture を持つ batch を alpha clip 用 PSO へ分ける。
		bool splitShadowAlphaClip = false;
		// Begin 失敗時に記録する理由。null なら depth-only / alpha-clip の別で記録する。
		const char* beginFailReason = nullptr;
	};
	enum class ForwardPassMode
	{
		AfterOpaque,            // Forward 描画: 不透明の直後に続けて描く
		AfterDeferredLighting,  // Deferred 描画: ライティング合成の後に描く
	};
	// 影行列の計算に使う、シーンカメラの視錐台。
	struct ShadowViewFrustum
	{
		DirectX::XMMATRIX camInvView;
		float tanHalfFov = 1.0f;
		float aspect = 1.0f;
		float nearDist = 0.1f;
		float farDist = 100.0f;
	};

	// 描画先・ルート引数
	std::pair<UINT, UINT> ResolveViewportSize() const;
	D3D12_CPU_DESCRIPTOR_HANDLE GetSceneOutputRtv() const;
	D3D12_CPU_DESCRIPTOR_HANDLE GetSceneOutputDsv() const;
	void SetFullViewport(ID3D12GraphicsCommandList* cmd, UINT width, UINT height) const;
	void SetSceneViewport(ID3D12GraphicsCommandList* cmd) const;
	void BindSceneOutputTargets(ID3D12GraphicsCommandList* cmd) const;
	void BindFrameRootResources(ID3D12GraphicsCommandList* cmd, uint32_t cameraCBIndex);
	void BindShadowCamera(ID3D12GraphicsCommandList* cmd, DirectX::FXMMATRIX view, DirectX::CXMMATRIX proj,
		const DirectX::XMFLOAT3& camPos, uint32_t cameraSlot, float cullingMargin);
	void RestoreSceneRenderState(ID3D12GraphicsCommandList* cmd);

	// バッチの描画
	void BindBatchForDraw(ID3D12GraphicsCommandList* cmd, const Batch& batch);
	void DrawBatch(ID3D12GraphicsCommandList* cmd, const Batch& batch);
	bool CanUseMeshShaderForBatch(const Batch& batch, bool psoReady, bool allowBright, const char** rejectReason);
	template <class ShouldDraw, class BeginRegular, class BeginMesh>
	void DrawMeshCapableBatches(ID3D12GraphicsCommandList* cmd, const MeshDrawOptions& options,
		ShouldDraw&& shouldDraw, BeginRegular&& beginRegular, BeginMesh&& beginMesh);
	template <class BeginFunc>
	void DrawPassBatches(ID3D12GraphicsCommandList* cmd, PassType pass, BeginFunc&& begin);

	// 描画待ち → Batch 化 → GPU アップロード
	bool HasValidDirectObjectRange(const DirectBatch& direct) const;
	bool IsDrawableDirectBatch(const DirectBatch& direct) const;
	size_t CountDrawableDirectObjects(size_t& outBatchCount) const;
	static bool IsSameBatchState(const Batch& b, const PendingInstance& inst);
	static bool IsSameDirectBatchState(const Batch& a, const Batch& b);
	static Batch MakeBatchFromInstance(const PendingInstance& inst, UINT baseIndex);
	ObjectDataGPU MakeObjectData(const PendingInstance& inst);
	UINT BuildBatches(size_t directBatchCount);
	bool EnsureObjectBufferCapacity(UINT neededSize);
	bool UploadObjectData(UINT packedObjectCount);

	// EndVelocity の段階。本編の ObjectData の後ろへ Velocity 用を追記して描く。
	void FinishVelocityPass();
	bool IsVelocityDirectBatch(const DirectBatch& direct) const;
	size_t CountVelocityDirectObjects(size_t& outBatchCount) const;
	// Velocity の描画待ちを、バッチにまとめやすい順に並べたポインタ列で返す。
	const std::vector<const PendingInstance*>& CollectVelocityInstances();
	void SetupVelocityRenderState(ID3D12GraphicsCommandList* cmd);
	static Batch MakeVelocityBatch(const PendingInstance& inst, UINT baseIndex);
	static bool IsSameVelocityBatchState(const Batch& b, const PendingInstance& inst);
	ObjectDataGPU MakeVelocityObjectData(const PendingInstance& inst);
	UINT BuildVelocityBatches(const std::vector<const PendingInstance*>& velocityInstances, size_t directBatchCount);
	bool UploadVelocityObjectData(UINT baseBytes, UINT packedObjectCount);
	bool CanUseVelocityMeshShader(const Batch& batch, const char** rejectReason) const;
	void DrawVelocityBatches(ID3D12GraphicsCommandList* cmd);

	// 影行列の計算
	DirectX::XMVECTOR ResolveMainLightDirection() const;
	void UpdateShadowLightMatrices();
	void SetFallbackShadowMatrices(DirectX::FXMVECTOR lightDir);
	void UpdateCascadeShadowMatrices(DirectX::FXMVECTOR lightDir, const ShadowViewFrustum& frustum);
	void UpdateExtraDirectionalShadowMatrices(const ShadowViewFrustum& frustum);

	// 影マップ・深度プリパス・空
	void DrawShadowCasters(ID3D12GraphicsCommandList* cmd);
	void UpdateCascadeShadowDiagnostics();
	void RenderDirectionalShadowMaps(ID3D12GraphicsCommandList* cmd);
	void RenderPointShadowMaps(ID3D12GraphicsCommandList* cmd);
	void RenderContactShadowDepthPrepass(ID3D12GraphicsCommandList* cmd);
	void RenderSkyAfterDepthPrepass(ID3D12GraphicsCommandList* cmd);

	// 本編パス
	// Deferred で GBuffer だけ書いた時は false を返す (残りは RenderForwardAfterDeferred で描く)。
	bool RenderOpaqueGeometry(ID3D12GraphicsCommandList* cmd);
	void RenderForwardPasses(ID3D12GraphicsCommandList* cmd, ForwardPassMode mode);
	void RenderGlassPass(ID3D12GraphicsCommandList* cmd);
	void RenderAuraPasses(ID3D12GraphicsCommandList* cmd);
	void RenderForegroundUnlit(ID3D12GraphicsCommandList* cmd);
	void RenderBrightMask(ID3D12GraphicsCommandList* cmd, const MeshDrawOptions& meshOptions);
	void ResetFrameDrawState();

	struct MaterialTableKey
	{
		UINT baseSrvIndex = UINT32_MAX;
		UINT shadowSrvIndex = UINT32_MAX;
		UINT normalSrvIndex = UINT32_MAX;
		UINT heightSrvIndex = UINT32_MAX;
		UINT metallicRoughnessSrvIndex = UINT32_MAX;
		UINT occlusionSrvIndex = UINT32_MAX;
		UINT emissiveSrvIndex = UINT32_MAX;
		UINT environmentSrvIndex = UINT32_MAX;
		UINT irradianceSrvIndex = UINT32_MAX;
		UINT prefilteredSrvIndex = UINT32_MAX;
		UINT brdfLutSrvIndex = UINT32_MAX;

		uintptr_t baseTexturePtr = 0;
		uintptr_t normalTexturePtr = 0;
		uintptr_t heightTexturePtr = 0;
		uintptr_t metallicRoughnessTexturePtr = 0;
		uintptr_t occlusionTexturePtr = 0;
		uintptr_t emissiveTexturePtr = 0;
		uintptr_t baseResourcePtr = 0;
		uintptr_t normalResourcePtr = 0;
		uintptr_t heightResourcePtr = 0;
		uintptr_t metallicRoughnessResourcePtr = 0;
		uintptr_t occlusionResourcePtr = 0;
		uintptr_t emissiveResourcePtr = 0;
		uint64_t baseRevision = 0;
		uint64_t normalRevision = 0;
		uint64_t heightRevision = 0;
		uint64_t metallicRoughnessRevision = 0;
		uint64_t occlusionRevision = 0;
		uint64_t emissiveRevision = 0;

		bool operator==(const MaterialTableKey& rhs) const
		{
			return baseSrvIndex == rhs.baseSrvIndex &&
				shadowSrvIndex == rhs.shadowSrvIndex &&
				normalSrvIndex == rhs.normalSrvIndex &&
				heightSrvIndex == rhs.heightSrvIndex &&
				metallicRoughnessSrvIndex == rhs.metallicRoughnessSrvIndex &&
				occlusionSrvIndex == rhs.occlusionSrvIndex &&
				emissiveSrvIndex == rhs.emissiveSrvIndex &&
				environmentSrvIndex == rhs.environmentSrvIndex &&
				irradianceSrvIndex == rhs.irradianceSrvIndex &&
				prefilteredSrvIndex == rhs.prefilteredSrvIndex &&
				brdfLutSrvIndex == rhs.brdfLutSrvIndex &&
				baseTexturePtr == rhs.baseTexturePtr &&
				normalTexturePtr == rhs.normalTexturePtr &&
				heightTexturePtr == rhs.heightTexturePtr &&
				metallicRoughnessTexturePtr == rhs.metallicRoughnessTexturePtr &&
				occlusionTexturePtr == rhs.occlusionTexturePtr &&
				emissiveTexturePtr == rhs.emissiveTexturePtr &&
				baseResourcePtr == rhs.baseResourcePtr &&
				normalResourcePtr == rhs.normalResourcePtr &&
				heightResourcePtr == rhs.heightResourcePtr &&
				metallicRoughnessResourcePtr == rhs.metallicRoughnessResourcePtr &&
				occlusionResourcePtr == rhs.occlusionResourcePtr &&
				emissiveResourcePtr == rhs.emissiveResourcePtr &&
				baseRevision == rhs.baseRevision &&
				normalRevision == rhs.normalRevision &&
				heightRevision == rhs.heightRevision &&
				metallicRoughnessRevision == rhs.metallicRoughnessRevision &&
				occlusionRevision == rhs.occlusionRevision &&
				emissiveRevision == rhs.emissiveRevision;
		}
	};

	struct MaterialTableKeyHash
	{
		template<class T>
		static void HashCombine(size_t& h, const T& v)
		{
			h ^= std::hash<T>{}(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
		}

		size_t operator()(const MaterialTableKey& key) const
		{
			size_t h = std::hash<UINT>{}(key.baseSrvIndex);
			HashCombine(h, key.shadowSrvIndex);
			HashCombine(h, key.normalSrvIndex);
			HashCombine(h, key.heightSrvIndex);
			HashCombine(h, key.metallicRoughnessSrvIndex);
			HashCombine(h, key.occlusionSrvIndex);
			HashCombine(h, key.emissiveSrvIndex);
			HashCombine(h, key.environmentSrvIndex);
			HashCombine(h, key.irradianceSrvIndex);
			HashCombine(h, key.prefilteredSrvIndex);
			HashCombine(h, key.brdfLutSrvIndex);
			HashCombine(h, key.baseTexturePtr);
			HashCombine(h, key.normalTexturePtr);
			HashCombine(h, key.heightTexturePtr);
			HashCombine(h, key.metallicRoughnessTexturePtr);
			HashCombine(h, key.occlusionTexturePtr);
			HashCombine(h, key.emissiveTexturePtr);
			HashCombine(h, key.baseResourcePtr);
			HashCombine(h, key.normalResourcePtr);
			HashCombine(h, key.heightResourcePtr);
			HashCombine(h, key.metallicRoughnessResourcePtr);
			HashCombine(h, key.occlusionResourcePtr);
			HashCombine(h, key.emissiveResourcePtr);
			HashCombine(h, key.baseRevision);
			HashCombine(h, key.normalRevision);
			HashCombine(h, key.heightRevision);
			HashCombine(h, key.metallicRoughnessRevision);
			HashCombine(h, key.occlusionRevision);
			HashCombine(h, key.emissiveRevision);
			return h;
		}
	};

	std::unordered_map<MaterialTableKey, D3D12_GPU_DESCRIPTOR_HANDLE, MaterialTableKeyHash> m_materialTableCache;

	HdriSource m_hdri;
	std::string m_lastHdriStatus;
	struct HdriAsyncState;
	std::unique_ptr<HdriAsyncState> m_hdriAsync;

	struct IblResourceSet
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> environmentCube;
		Microsoft::WRL::ComPtr<ID3D12Resource> irradianceCube;
		Microsoft::WRL::ComPtr<ID3D12Resource> prefilteredCube;
		Microsoft::WRL::ComPtr<ID3D12Resource> brdfLut;
		UINT environmentSrvIndex = UINT32_MAX;
		UINT irradianceSrvIndex = UINT32_MAX;
		UINT prefilteredSrvIndex = UINT32_MAX;
		UINT brdfLutSrvIndex = UINT32_MAX;
		bool valid = false;
	};

	IblResourceSet m_ibl;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_skyboxPso;
	bool m_skyboxEnabled = true;

	bool InitIblResources(ID3D12Device* dev, bool previewOnly = false);
	void ReleaseIblResources();
	bool InitSkyboxPipeline(ID3D12Device* dev);
	// Init() の段階。
	bool InitShadowMapResources(ID3D12Device* dev);
	bool InitShaderPipelines(ID3D12Device* dev);
	void WriteInitialCameraConstants();
	void ResetDefaultLightData();
	void DrawSkybox(ID3D12GraphicsCommandList* cmd);

	// ---- 宇宙の天体（巨星・輪・衛星・遠くの小さな惑星・小惑星）。StandardShader_SkyBodies.cpp ----
	// 以前は Skybox_PS の中で解析的に描いていた球を、glTF メッシュ（Asset/Model/MyGame/エフェクト/SpaceBodies）で描く。
	// 空と同じく無限遠の物として、空を描いた直後に遠平面の深度で重ねる。銀河・流れ星は Skybox_PS のまま。
	struct SkyBodyConstants
	{
		DirectX::XMFLOAT4X4 model; // 行優先。モデル → 環境空間（カメラ相対）
		DirectX::XMFLOAT4 sunDir;
		DirectX::XMFLOAT4 sunLight;
		DirectX::XMFLOAT4 fill;
		DirectX::XMFLOAT4 body;
		DirectX::XMFLOAT4 planet;
		DirectX::XMFLOAT4 axis;
		DirectX::XMFLOAT4 ring;
		DirectX::XMFLOAT4 atmos;
		DirectX::XMFLOAT4 tint;
		DirectX::XMFLOAT4 extra;
	};
	enum SkyBodyPso : int
	{
		SkyBodyPso_AlphaCullBack = 0,
		SkyBodyPso_AlphaCullFront,
		SkyBodyPso_AlphaCullNone,
		SkyBodyPso_AddCullBack,
		SkyBodyPso_AddCullFront,
		SkyBodyPso_Count
	};
	static constexpr uint32_t kSkyBodyDrawsPerFrame = 48;
	static constexpr int kSkyBodyVariantCount = 3;
	static constexpr int kSkyAsteroidShapeCount = 3;
	struct SkyBodyModelSet
	{
		std::shared_ptr<ModelData> planet;
		std::shared_ptr<ModelData> ring;
		std::shared_ptr<ModelData> moon;
		std::shared_ptr<ModelData> farPlanet;
		bool attempted = false;
	};
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_skyBodyPso[SkyBodyPso_Count];
	ConstantBuffer<SkyBodyConstants> m_cbSkyBodies;
	SkyBodyModelSet m_skyBodyModels[kSkyBodyVariantCount];
	std::shared_ptr<ModelData> m_skyAsteroidModels[kSkyAsteroidShapeCount];
	bool m_skyAsteroidModelsAttempted = false;

	bool InitSkyBodyPipelines(ID3D12Device* dev);
	void ReleaseSkyBodyResources();
	void EnsureSkyBodyModels(int variant);
	void DrawSkyBodies(ID3D12GraphicsCommandList* cmd);


	UINT m_activeFrame = 0;
	CameraConstantBuffer m_sceneCameraCache{};
	bool m_hasSceneCameraCache = false;

	D3D12_CPU_DESCRIPTOR_HANDLE m_outputRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_outputDsv{};
	bool m_hasOutputTargets = false;

	D3D12_CPU_DESCRIPTOR_HANDLE m_gbufferNormalRoughnessRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_gbufferMaterialRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_gbufferEmissiveRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_gbufferAlbedoRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_gbufferPbrExtraRtv{};
	bool m_hasGBufferTargets = false;
	bool m_deferredGeometryPass = false;
	bool m_deferredGeometryPending = false;
	uint32_t m_outputWidth = 0;
	uint32_t m_outputHeight = 0;

	D3D12_CPU_DESCRIPTOR_HANDLE m_brightMaskRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_brightMaskDsv{};
	bool m_hasBrightMaskTargets = false;
	int  m_brightScopeDepth = 0; // BeginBrightScope / EndBrightScope のネスト数。

	DirectX::XMFLOAT4X4 m_sceneViewRaw{};
	DirectX::XMFLOAT4X4 m_sceneProjRaw{};
	bool m_hasSceneViewProjRaw = false;

	struct FrustumCache
	{
		uint32_t frame = 0;
		DirectX::BoundingFrustum fr{};
		bool valid = false;
	};
	FrustumCache m_frustumCache{};
	bool m_frustumDirty = true;

	int m_suppressVelocityDepth = 0;
	int m_suppressDxrRegistrationDepth = 0;
	int m_foregroundDrawDepth = 0;
	int m_editorOutlineScopeDepth = 0;
	DirectX::XMFLOAT4 m_editorOutlineColor{ 1.0f, 0.58f, 0.08f, 1.0f };
	int m_auraScopeDepth = 0;
	AuraParams m_auraParams{};
	int m_dissolveScopeDepth = 0;
	DissolveParams m_dissolveParams{};

	bool IsCurrentDrawVelocityAllowed() const { return m_suppressVelocityDepth <= 0 && m_editorOutlineScopeDepth <= 0 && m_auraScopeDepth <= 0; }
	// ディゾルブ中のモデルはDXRへ登録しない。反射側は clip されないので、崩れかけの体が反射に丸ごと映ってしまう。
	bool IsCurrentDrawDxrRegistrationAllowed() const { return m_suppressDxrRegistrationDepth <= 0 && m_editorOutlineScopeDepth <= 0 && m_auraScopeDepth <= 0 && m_dissolveScopeDepth <= 0; }

	bool EnsureSceneFrustumCache();
	bool IsWorldSphereVisibleForPass(const DirectX::XMFLOAT3& worldCenter, float worldRadius, PassType pass);
	bool IsPendingInstanceVisible(const PendingInstance& inst);

	D3D12_GPU_DESCRIPTOR_HANDLE GetMaterialTable(
		const Texture* baseTexture,
		const Texture* normalTexture,
		const Texture* heightTexture,
		const Texture* metallicRoughnessTexture,
		const Texture* occlusionTexture,
		const Texture* emissiveTexture);

	DirectX::XMFLOAT3 AddBrightEmissive(const DirectX::XMFLOAT3& e) const;

	float m_brightEmissiveAdd = 0.0f;


	VelocityShader m_velocityShader;

	DirectX::XMFLOAT4X4 m_prevViewProjT{};
	DirectX::XMFLOAT2   m_currJitterPx{};
	DirectX::XMFLOAT2   m_prevJitterPx{};
	UINT               m_mvWidth = 0;
	UINT               m_mvHeight = 0;
	bool               m_hasVelocityParams = false;


};

// 旧コードのソース互換性用。新規コードでは StandardShader を使用する。
using standardShader = StandardShader;
