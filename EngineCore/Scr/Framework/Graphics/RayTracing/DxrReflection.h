#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Geometry/Mesh.h"
#include <DirectXMath.h>
#include <d3d12.h>
#include <wrl.h>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>

class Texture;

class ENGINECORE_API DxrReflection
{
public:
	struct Settings
	{
		bool  enable = true;
		float strength = 0.76f;
		float maxDistance = 90.0f;
		bool  enableCasterDistanceCull = true;
		float casterCullDistance = 105.0f;
		float casterCullPadding = 10.0f;
		bool  enableInstanceBudget = true;
		int   maxDxrInstances = 24;
		bool  enableSkinnedCasterLimit = true;
		int   maxSkinnedCasters = 0;
		float skinnedCasterCullDistance = 50.0f;
		float normalBias = 0.045f;
		float roughnessFadeStart = 0.15f;
		float roughnessFadeEnd = 0.78f;
		int   maxRecursionDepth = 1;
		int   debugMode = 0;
		int   traceMode = 0;
		int   traceResolutionDivisor = 4;
		bool  checkerboardTrace = false;
		bool  edgeAwareResolve = false;
		float edgeAwareResolveStrength = 1.0f;
		bool  fastMaterialOnlyHits = true;
		bool  resolveMaterialOnlyColorFromScene = false;
		bool  blurLowResReflection = true;
		float lowResBlurRadius = 14.00f;
		float lowResBlurStrength = 1.0f;
		bool  preferFastDxrBuild = true;
		bool  reuseStaticReflection = true;
		bool  updateOnlyWhenNeeded = true;
		bool  allowDynamicReceiverReuse = true;
		int   forceRefreshIntervalFrames = 0;
		bool  enableCpuSkinningMultithread = true;
		int   cpuSkinningThreadThresholdVertices = 1800;
		bool  skipSsrWhenDxr = true;
	};

	struct CpuProfile
	{
		double buildTlasMs = 0.0;
		double dispatchRecordMs = 0.0;
		double compositeRecordMs = 0.0;
		bool reusedPreviousOutput = false;
		bool signatureChanged = false;
		bool dynamicReceiverBlockedReuse = false;
		uint32_t framesSinceLastFullUpdate = 0;
	};

	struct Instance
	{
		const Mesh* mesh = nullptr;
		DirectX::XMFLOAT4X4 world{};
		DirectX::XMFLOAT4   baseColor{ 1, 1, 1, 1 };
		float metallic = 0.0f;
		float roughness = 1.0f;
		const Texture* baseColorTexture = nullptr;
		const Texture* metallicRoughnessTexture = nullptr;
		bool skinned = false;
		std::vector<DirectX::XMFLOAT4X4> skinMatrices;
		uint64_t registrationKey = 0;
		float _pad[1]{};
	};

	static DxrReflection& InstanceRef();

	bool Init(uint32_t width, uint32_t height, DXGI_FORMAT outputFormat = DXGI_FORMAT_R16G16B16A16_FLOAT);
	void Term();
	bool IsSupported() const { return m_supported; }
	bool IsReady() const { return m_supported && m_initialized && m_inlinePso && m_inlineRootSig; }
	const std::string& GetStatusText() const { return m_statusText; }
	uint32_t GetRegisteredInstanceCount() const { return static_cast<uint32_t>(m_instances.size()); }

	void BeginScene();
	void BeginScene(const Settings& settings, const DirectX::XMFLOAT3& cameraWorldPos);
	void MarkDynamicReceiverThisFrame();
	void RegisterInstance(const Mesh* mesh, const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& baseColor, float metallic, float roughness, const Texture* baseColorTexture = nullptr, const Texture* metallicRoughnessTexture = nullptr);
	void RegisterInstance(const Mesh* mesh, const DirectX::XMFLOAT4X4& world, const DirectX::XMFLOAT4& baseColor, float metallic, float roughness, const Texture* baseColorTexture = nullptr, const Texture* metallicRoughnessTexture = nullptr);
	void RegisterSkinnedInstance(const Mesh* mesh, const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& baseColor, float metallic, float roughness, const std::vector<DirectX::XMFLOAT4X4>& skinMatrices, const Texture* baseColorTexture = nullptr, const Texture* metallicRoughnessTexture = nullptr);
	void RegisterSkinnedInstance(const Mesh* mesh, const DirectX::XMFLOAT4X4& world, const DirectX::XMFLOAT4& baseColor, float metallic, float roughness, const std::vector<DirectX::XMFLOAT4X4>& skinMatrices, const Texture* baseColorTexture = nullptr, const Texture* metallicRoughnessTexture = nullptr);

	bool Dispatch(
		ID3D12GraphicsCommandList* baseCmd,
		D3D12_GPU_DESCRIPTOR_HANDLE depthSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSrv,
		const DirectX::XMFLOAT4X4& invView,
		const DirectX::XMFLOAT4X4& invProj,
		const DirectX::XMFLOAT4X4& viewProj,
		const Settings& settings);

	bool Composite(
		ID3D12GraphicsCommandList* cmd,
		D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE materialSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE normalRoughnessSrv,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		uint32_t width,
		uint32_t height,
		const Settings& settings);

	const CpuProfile& GetLastCpuProfile() const { return m_lastCpuProfile; }
	D3D12_GPU_DESCRIPTOR_HANDLE GetReflectionSrv() const { return m_outputSrvGpu; }
	ID3D12Resource* GetReflectionResource() const { return m_output.Get(); }
	void TransitionOutput(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES newState);

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	struct Blas
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> result;
		Microsoft::WRL::ComPtr<ID3D12Resource> scratch;
	};

	struct InstanceGpu
	{
		DirectX::XMFLOAT4 baseColor;
		float metallic;
		float roughness;
		uint32_t vertexOffset;
		uint32_t indexOffset;
		uint32_t indexCount;
		uint32_t baseColorSrvIndex;
		uint32_t metallicRoughnessSrvIndex;
		uint32_t flags;
		uint32_t _pad0;
		DirectX::XMFLOAT4 worldCol0;
		DirectX::XMFLOAT4 worldCol1;
		DirectX::XMFLOAT4 worldCol2;
	};

	struct VertexGpu
	{
		DirectX::XMFLOAT3 position;
		DirectX::XMFLOAT3 normal;
		DirectX::XMFLOAT4 color;
		DirectX::XMFLOAT2 uv;
	};

	struct PackedInstanceRange
	{
		uint32_t vertexOffset = 0;
		uint32_t indexOffset = 0;
		uint32_t indexCount = 0;
		uint32_t vertexCount = 0;
		bool skinned = false;
	};

	struct ReceiverGeometryInfo
	{
		bool valid = false;
		float maxExtent = 0.0f;
		float minExtent = 0.0f;
	};

	struct StaticExactGeometryCache
	{
		uint64_t sequenceHash = 0;
		uint32_t instanceCount = 0;
		uint32_t vertexCount = 0;
		uint32_t indexCount = 0;
		std::vector<PackedInstanceRange> ranges;
		std::vector<VertexGpu> vertices;
		std::vector<uint32_t> indices;
	};

	struct RayCB
	{
		DirectX::XMFLOAT4X4 invView;
		DirectX::XMFLOAT4X4 invProj;
		DirectX::XMFLOAT4X4 viewProj;
		DirectX::XMFLOAT4 screenSize;
		DirectX::XMFLOAT4 params0;
		DirectX::XMFLOAT4 params1;
		DirectX::XMFLOAT4 params2;
	};

	struct CompositeCB
	{
		DirectX::XMFLOAT4 params;
		DirectX::XMFLOAT4 params2;
		DirectX::XMFLOAT4 params3;
	};

	bool CheckSupport();
	bool EnsureOutput(uint32_t width, uint32_t height, DXGI_FORMAT format);
	bool EnsureInlinePipeline();
	bool EnsureCompositePipeline();
	bool EnsureBlas(const Mesh* mesh, ID3D12GraphicsCommandList4* cmd);
	bool BuildTlas(ID3D12GraphicsCommandList4* cmd, const DirectX::XMFLOAT3& cameraWorldPos, const Settings& settings);
	// BuildTlas の段階。
	struct TlasCullCounts
	{
		unsigned int distance = 0;
		unsigned int skinnedLimit = 0;
		unsigned int budget = 0;
	};
	struct FrameResources;
	// 距離・スキン数上限・予算でキャスターを減らす。全部消えたら false。
	bool CullTlasInstances(const DirectX::XMFLOAT3& cameraWorldPos, const Settings& settings, TlasCullCounts& outCulled);
	FrameResources& AcquireFrameResources();
	// 静的メッシュの並びが変わった時だけ、正確な陰影用の静的頂点キャッシュを作り直す。
	bool RefreshStaticExactGeometry(UINT instanceCount, bool& outRebuilt);
	// インスタンスごとの頂点範囲を決め、スキンメッシュはこのフレームの姿勢で頂点を作る。
	bool PackInstanceGeometry(UINT instanceCount, bool exactStaticShading, UINT& outSkinnedCount);
	bool UploadInstanceGeometry(FrameResources& fr, bool exactStaticShading);
	bool BuildSkinnedBlases(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount);
	bool WriteInstanceDescs(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount);
	bool WriteInstanceMaterials(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount);
	bool BuildTopLevel(ID3D12GraphicsCommandList4* cmd, FrameResources& fr, UINT instanceCount);

	// 加速構造の構築。Prepare でサイズを調べてバッファを用意し、Record で構築コマンドと UAV バリアを積む。
	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS PerFrameBuildFlags() const;
	bool PrepareAccelerationStructure(
		const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
		Microsoft::WRL::ComPtr<ID3D12Resource>& result,
		Microsoft::WRL::ComPtr<ID3D12Resource>& scratch,
		const char* zeroSizeStatus);
	void RecordAccelerationStructureBuild(
		ID3D12GraphicsCommandList4* cmd,
		const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs,
		ID3D12Resource* result,
		ID3D12Resource* scratch);
	bool ShouldConsiderCandidate(const DirectX::XMFLOAT4X4& world, bool skinned) const;
	bool IsLikelyReflectionReceiverOnlyCached(const Mesh* mesh, float metallic, float roughness, const DirectX::XMFLOAT4& baseColor);
	bool TryRegisterCandidate(Instance&& instance, uint64_t key);
	bool EnsureUploadBuffer(UINT64 byteSize, Microsoft::WRL::ComPtr<ID3D12Resource>& buffer);
	bool EnsureDefaultBuffer(UINT64 byteSize, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initialState, Microsoft::WRL::ComPtr<ID3D12Resource>& buffer);
	bool UpdateUploadBuffer(ID3D12Resource* buffer, const void* data, UINT64 byteSize);
	bool UpdateUploadBufferRegion(ID3D12Resource* buffer, UINT64 offsetBytes, const void* data, UINT64 byteSize);
	void SetStatus(const char* fmt, ...);

	Microsoft::WRL::ComPtr<ID3D12Device5> m_device5;
	bool m_supported = false;
	bool m_initialized = false;
	bool m_inlineSupported = false;
	uint32_t m_width = 0;
	uint32_t m_height = 0;
	DXGI_FORMAT m_format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	std::string m_statusText = "not initialized";

	std::vector<Instance> m_instances;
	std::unordered_set<uint64_t> m_instanceKeys;
	bool m_registrationCameraValid = false;
	DirectX::XMFLOAT3 m_registrationCameraWorldPos{};
	bool m_registrationDistanceCullEnabled = false;
	float m_registrationCullDistanceSq = 0.0f;
	bool m_registrationBudgetEnabled = false;
	uint32_t m_registrationMaxInstances = 0;
	bool m_registrationRejectAllSkinned = false;

	// TLAS build scratch is retained between frames to avoid allocator spikes.
	std::vector<PackedInstanceRange> m_tlasRangesScratch;
	std::vector<VertexGpu> m_dynamicVerticesScratch;
	std::vector<uint32_t> m_dynamicIndicesScratch;
	std::vector<D3D12_RAYTRACING_INSTANCE_DESC> m_instanceDescScratch;
	std::vector<InstanceGpu> m_instanceGpuScratch;
	std::unordered_map<const Mesh*, ReceiverGeometryInfo> m_receiverGeometryCache;

	std::unordered_map<const Mesh*, Blas> m_blas;
	bool m_preferFastDxrBuild = true;
	bool m_fastMaterialOnlyHits = true;
	StaticExactGeometryCache m_staticExactGeometry;
	bool m_hasReusableReflectionOutput = false;
	uint64_t m_lastReflectionReuseSignature = 0;
	bool m_hasDynamicReceiverThisFrame = false;
	uint32_t m_framesSinceLastFullReflectionUpdate = 0;
	CpuProfile m_currentCpuProfile{};
	CpuProfile m_lastCpuProfile{};

	struct FrameResources
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> tlas;
		Microsoft::WRL::ComPtr<ID3D12Resource> tlasScratch;
		Microsoft::WRL::ComPtr<ID3D12Resource> instanceDescUpload;
		Microsoft::WRL::ComPtr<ID3D12Resource> instanceDataUpload;
		Microsoft::WRL::ComPtr<ID3D12Resource> vertexDataUpload;
		Microsoft::WRL::ComPtr<ID3D12Resource> indexDataUpload;
		Microsoft::WRL::ComPtr<ID3D12Resource> rayCb;
		Microsoft::WRL::ComPtr<ID3D12Resource> compositeCb;

		// 毎フレームBLASは、現在姿勢が必要なスキンメッシュだけに使う。
		std::vector<Blas> instanceBlas;

		bool staticExactGeometryUploaded = false;
		uint64_t staticExactGeometryHash = 0;
	};

	std::vector<FrameResources> m_frameResources;
	uint32_t m_activeFrameResource = 0;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_output;
	UINT m_outputSrvIndex = UINT32_MAX;
	UINT m_outputUavIndex = UINT32_MAX;
	D3D12_GPU_DESCRIPTOR_HANDLE m_outputSrvGpu{};
	D3D12_GPU_DESCRIPTOR_HANDLE m_outputUavGpu{};
	D3D12_RESOURCE_STATES m_outputState = D3D12_RESOURCE_STATE_COMMON;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_inlineRootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_inlinePso;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_compositeRootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_compositePso;
	ShaderReloadHandle m_shaderReload;
};
