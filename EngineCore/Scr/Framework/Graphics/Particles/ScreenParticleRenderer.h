#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <vector>
#include <wrl.h>
#include <d3d12.h>
#include <DirectXMath.h>

class Texture;

// =====================================================================
// 画面上の粒（Sprite2D パスに描く2Dの粒）をまとめて描くレンダラー。
//
// 以前は粒1個ごとに SpriteShader::DrawRegionVfx（CB更新 + DrawInstanced(4,1)）を呼んでいたので、
// 粒が2000個あれば2000回のドローコールになっていた。ここでは粒のデータを1本のバッファへ詰め、
// 「画像 × ブレンド」ごとに DrawInstanced(4, N) を1回だけ出す。
//
// 2つの経路がある。
//  - CPU経路: 動かす・画面へ映すのはCPU。結果（中心・大きさ・回転・色）を詰めてインスタンス描画する。
//  - GPU経路: 粒の状態をGPUのバッファ（プール）に置き、Compute Shader で動かし、
//             Vertex Shader で画面へ映す。CPUは「新しく出す粒」を送るだけ。
//
// どちらも Sprite2D パスの中（SpriteShader::Begin の後）で呼ぶ。
// 描き終わったら EndBatch() を呼び、SpriteShader の状態へ戻すこと。
//
// GPU資源はホットリロードされるプラグインDLLではなく EngineCore 側に置き、
// DLLの差し替えで使用中のバッファが消えないようにしている。
// =====================================================================

// CPU経路の1粒。座標は SpriteShader と同じ「画面中心が原点・右と上が正のピクセル（仮想キャンバス）」。
// HLSL の StructuredBuffer と同じ並び（64バイト）。
struct ScreenParticleInstance
{
	DirectX::XMFLOAT2 center{ 0.0f, 0.0f };
	DirectX::XMFLOAT2 size{ 1.0f, 1.0f };
	DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
	DirectX::XMFLOAT4 uvRect{ 0.0f, 0.0f, 1.0f, 1.0f }; // u0, v0, u1, v1
	float rotation = 0.0f;
	// カメラからの距離。0 より大きければ、深度バッファで物の裏の粒を隠す（3Dの光の粒用）。
	// 0 なら隠さない（画面上の2Dの粒）。
	float occlusionDepth = 0.0f;
	float pad1 = 0.0f;
	float pad2 = 0.0f;
};
static_assert(sizeof(ScreenParticleInstance) == 64, "ScreenParticleInstance must match HLSL layout");

// GPU経路の1粒。プールに置かれ、Compute Shader が動かす。HLSL と同じ並び（128バイト）。
// 動かし方は sys_GimmickFx の CPU 版（Simulate）と同じ式。
struct GpuScreenParticle
{
	DirectX::XMFLOAT3 anchor{ 0.0f, 0.0f, 0.0f }; // ワールド位置（毎フレーム画面へ映す）
	float age = 0.0f;
	DirectX::XMFLOAT2 offset{ 0.0f, 0.0f };       // 画面上のずれ（2Dの単位）
	DirectX::XMFLOAT2 velocity{ 0.0f, 0.0f };
	float gravity = 0.0f;
	float drag = 0.0f;
	float life = 1.0f;
	float delay = 0.0f;
	float size0 = 0.5f;
	float size1 = 0.5f;
	float rotation = 0.0f;
	float spin = 0.0f;
	DirectX::XMFLOAT4 color0{ 1.0f, 1.0f, 1.0f, 1.0f };
	DirectX::XMFLOAT4 color1{ 1.0f, 1.0f, 1.0f, 0.0f };
	float swayAmplitude = 0.0f;
	float swayFrequency = 0.0f;
	float swayPhase = 0.0f;
	float fadeIn = 0.08f;
	float stretch = 0.0f;
	float flip = 0.0f;
	std::uint32_t flags = 0;    // GpuScreenParticleFlags
	std::uint32_t drawKey = 0;  // どの描画（画像・絵柄）で描くか
};
static_assert(sizeof(GpuScreenParticle) == 128, "GpuScreenParticle must match HLSL layout");

namespace GpuScreenParticleFlags
{
	constexpr std::uint32_t Flat = 1u << 0;            // 地面に広がる輪（縦をつぶす）
	constexpr std::uint32_t AlignToVelocity = 1u << 1; // 動く向きへ回して伸ばす
}

// GPU経路の描画パラメーター（1回の DrawGpuPool ごと）。
struct GpuScreenParticleDrawParams
{
	DirectX::XMFLOAT4X4 viewProjection{}; // 行ベクトル（XMMATRIX と同じ）。転置はレンダラーが行う
	std::uint32_t drawKey = 0;
	float unitPixels = 100.0f;      // 2Dの単位1つが基準距離で何ピクセルか
	float referenceDepth = 12.0f;
	float depthScaleMin = 0.3f;
	float depthScaleMax = 1.15f;
	float sizeScale = 1.0f;
	float alphaScale = 1.0f;        // 演出で画面が覆われている間は 0 へ
	float flatSquash = 0.38f;
	float softLimitPixels = 1.0e9f; // これより大きい粒は薄くする
	float hardLimitPixels = 1.0e9f; // これより大きくしない
	float ndcCull = 1.6f;           // 画面外のこれより外は描かない
};

// ---------------------------------------------------------------------
// 3Dの光の粒（ワールド空間。軌跡・輪・霊気など）。GPU経路のプールの1粒。HLSL と同じ並び（80バイト）。
// 1粒 = 光の広がり + 芯 の2枚で描く（以前の sys_AmbientMotes と同じ見た目）。
// ---------------------------------------------------------------------
struct GpuWorldParticle
{
	DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
	float age = 0.0f;
	DirectX::XMFLOAT3 velocity{ 0.0f, 0.0f, 0.0f };
	float life = 1.0f;
	DirectX::XMFLOAT3 color{ 1.0f, 1.0f, 1.0f };
	float radius = 0.05f;          // 光の芯の半径（m）
	float gravity = 0.0f;          // 下向きの加速度（負なら昇る）
	float drag = 1.0f;
	float sway = 0.0f;             // 揺れの加速度（m/秒²）
	float swayFrequency = 0.5f;
	float swayPhase = 0.0f;
	std::uint32_t flags = 0;       // GpuWorldParticleFlags
	float flash = 0.0f;            // 跳ねた瞬間の明るさ（CPU版だけが使う）
	float pad = 0.0f;
};
static_assert(sizeof(GpuWorldParticle) == 80, "GpuWorldParticle must match HLSL layout");

namespace GpuWorldParticleFlags
{
	constexpr std::uint32_t Floating = 1u << 0; // 空中に漂う光（そよ風に乗る・ゆっくり灯って消える）
}

// 空中を漂う光の場の1粒。HLSL と同じ並び（80バイト）。
struct GpuMote
{
	DirectX::XMFLOAT3 home{};
	float excite = 0.0f;
	DirectX::XMFLOAT3 offset{};
	float visibility = 0.0f;
	DirectX::XMFLOAT3 offsetVelocity{};
	float radius = 0.05f;
	DirectX::XMFLOAT3 drift{};
	float phase = 0.0f;
	float twinkleSpeed = 1.0f;
	float wanderFrequency = 0.3f;
	float wanderAmplitude = 0.1f;
	std::uint32_t color = 0;
};
static_assert(sizeof(GpuMote) == 80, "GpuMote must match HLSL layout");

// 光の粒（3D）を描く条件。
struct GlowDrawParams
{
	DirectX::XMFLOAT4X4 viewProjection{}; // 行ベクトル（XMMATRIX と同じ）
	float focalPixels = 1.0f;             // 1m先の1mが2Dキャンバスの何単位になるか
	float brightness = 1.0f;
	float sizeScale = 1.0f;
	float time = 0.0f;
	float proj33 = 1.0f;                  // 深度を距離へ戻すための投影行列の値
	float proj43 = 0.0f;
	bool occlusion = true;                // 深度バッファで物の裏の粒を隠す
	// 漂う光の場だけが使う。
	DirectX::XMFLOAT3 fieldCenter{};
	DirectX::XMFLOAT3 fieldExtents{ 1.0f, 1.0f, 1.0f };
	float flowTime = 0.0f;
	DirectX::XMFLOAT4 palette[4]{};
};

struct GpuWorldSimParams
{
	float dt = 0.0f;
	float time = 0.0f;
	float breezeStrength = 1.0f;
};

struct GpuMoteSeedParams
{
	std::uint32_t count = 0;
	DirectX::XMFLOAT3 center{};
	DirectX::XMFLOAT3 extents{ 1.0f, 1.0f, 1.0f };
	std::uint32_t seed = 1;
	float paletteWeights[4]{ 0.42f, 0.34f, 0.14f, 0.10f };
};

struct GpuMoteSimParams
{
	float dt = 0.0f;
	float flowDt = 0.0f;       // 時間操作込みの dt（巻き戻しで負）
	float flowTime = 0.0f;
	float time = 0.0f;
	DirectX::XMFLOAT3 fieldCenter{};
	DirectX::XMFLOAT3 fieldExtents{ 1.0f, 1.0f, 1.0f };
	bool hasPlayer = false;
	DirectX::XMFLOAT3 chest{};
	DirectX::XMFLOAT3 playerVelocity{};
	float interaction = 1.0f;
	float interactionRadius = 2.8f;
	std::uint32_t shockCount = 0;
	DirectX::XMFLOAT4 shocks[4]{};   // xyz: 中心, w: 強さ
	float shockRadius[4]{};
	DirectX::XMFLOAT4X4 viewProjection{};
	float proj33 = 1.0f;
	float proj43 = 0.0f;
	bool occlusion = true;
};

enum class GpuPoolKind : std::uint8_t
{
	Screen = 0, // GpuScreenParticle（画面上の2Dの粒）
	World,      // GpuWorldParticle（3Dの光の粒）
	Mote,       // GpuMote（空中を漂う光の場）
};

class ENGINECORE_API ScreenParticleRenderer
{
public:
	using PoolHandle = std::uint32_t;
	static constexpr PoolHandle kInvalidPool = 0;

	ScreenParticleRenderer() = default;
	~ScreenParticleRenderer() = default;
	// DLL から公開するクラスは暗黙のコピーまで生成されるので、unique_ptr を持つ以上は明示的に禁止する。
	ScreenParticleRenderer(const ScreenParticleRenderer&) = delete;
	ScreenParticleRenderer& operator=(const ScreenParticleRenderer&) = delete;

	bool Init();
	void Term();
	bool IsReady() const { return m_ready; }

	// ---- CPU経路 ----
	// 1枚の画像の粒をまとめて1回で描く。additive なら加算（光）、そうでなければ通常のアルファ。
	// occlusionDepth を入れた粒を深度で隠す時は proj33 / proj43 を渡す（無ければ隠さない）。
	void DrawInstances(const Texture& texture, const ScreenParticleInstance* instances, std::uint32_t count, bool additive,
		const float* proj33And43 = nullptr);

	// ---- シーンの深度 ----
	// FrameRenderer が Sprite2D パスの前に、そのフレームのシーン深度（読める状態にした SRV）を渡す。
	// 3Dの光の粒は、これで物の裏を隠す。渡されていないフレームは隠さない。
	void SetSceneDepth(D3D12_GPU_DESCRIPTOR_HANDLE srv);
	bool HasSceneDepth() const;

	// ---- GPU経路 ----
	PoolHandle CreateGpuPool(std::uint32_t capacity, GpuPoolKind kind = GpuPoolKind::Screen);
	void DestroyGpuPool(PoolHandle handle);
	// 次の SimulateGpuPool で全部の粒を消す。
	void ClearGpuPool(PoolHandle handle);
	std::uint32_t GetGpuPoolCapacity(PoolHandle handle) const;
	// 新しい粒を入れ、全部の粒を dt 秒動かす（Compute Shader）。1フレームに1回呼ぶ。
	// 容量を超えた分は古い粒から上書きする。
	void SimulateGpuPool(PoolHandle handle, const GpuScreenParticle* spawns, std::uint32_t spawnCount, float dt);
	// プールの粒のうち params.drawKey のものを、1回のドローコールで描く。
	void DrawGpuPool(PoolHandle handle, const Texture& texture, const GpuScreenParticleDrawParams& params, bool additive);

	// ---- GPU経路（3Dの光の粒） ----
	void SimulateWorldPool(PoolHandle handle, const GpuWorldParticle* spawns, std::uint32_t spawnCount, const GpuWorldSimParams& params);
	void DrawWorldPool(PoolHandle handle, const Texture& texture, const GlowDrawParams& params);

	// ---- GPU経路（空中を漂う光の場） ----
	// count 個の粒を箱の中にまき直す（数や場所が大きく変わった時）。
	void SeedMotePool(PoolHandle handle, const GpuMoteSeedParams& params);
	std::uint32_t GetMoteCount(PoolHandle handle) const;
	void SimulateMotePool(PoolHandle handle, const GpuMoteSimParams& params);
	void DrawMotePool(PoolHandle handle, const Texture& texture, const GlowDrawParams& params);

	// SpriteShader の PSO / ルートシグネチャへ戻す。粒を描いた後に1回呼ぶ。
	void EndBatch();

	// デバッグ表示用（このフレームに出したドローコール・粒の数）。
	struct Stats
	{
		std::uint32_t drawCalls = 0;
		std::uint32_t cpuInstances = 0;
		std::uint32_t gpuDispatches = 0;
		std::uint32_t gpuSpawns = 0;
		std::uint32_t gpuMotes = 0;
	};
	const Stats& GetLastFrameStats() const { return m_lastStats; }

private:
	struct UploadAllocation
	{
		void* cpu = nullptr;
		D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
	};

	struct GpuPool
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
		GpuPoolKind kind = GpuPoolKind::Screen;
		std::uint32_t capacity = 0;
		std::uint32_t head = 0;
		std::uint32_t moteCount = 0;    // Mote: まいた粒の数
		std::uint32_t moteSeedPending = 0;
		GpuMoteSeedParams moteSeed{};
		bool needsClear = true;
		D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
		std::uint64_t stateFrame = 0;
	};

	bool CreateRootSignatures();
	bool CreatePipelines();
	bool CreateUploadRing();
	void BeginFrameIfNeeded();
	bool AllocateUpload(std::size_t bytes, UploadAllocation& out);
	// pso: 0 CPU経路, 1 画面上のGPU経路, 2 3Dの光の粒, 3 漂う光
	void BindGraphics(int pso, bool additive);
	void BindDepthTable(ID3D12GraphicsCommandList* cmd, D3D12_GPU_DESCRIPTOR_HANDLE fallback, bool compute);
	bool DepthAvailable() const;
	void DispatchWorld(ID3D12GraphicsCommandList* cmd, GpuPool& pool, ID3D12PipelineState* pso, const void* constants, std::size_t bytes, UINT groups, D3D12_GPU_VIRTUAL_ADDRESS spawns);
	void TransitionPool(ID3D12GraphicsCommandList* cmd, GpuPool& pool, D3D12_RESOURCE_STATES next);
	GpuPool* FindPool(PoolHandle handle);
	const GpuPool* FindPool(PoolHandle handle) const;

	bool m_ready = false;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_graphicsRootSig;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_computeRootSig;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_worldComputeRootSig;
	// [pso][additive]  pso: 0 CPU経路, 1 画面上のGPU経路, 2 3Dの光の粒, 3 漂う光
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_graphicsPso[4][2];
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_worldClearPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_worldSpawnPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_worldUpdatePso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_moteSeedPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_moteUpdatePso;
	D3D12_GPU_DESCRIPTOR_HANDLE m_sceneDepthSrv{};
	std::uint64_t m_sceneDepthFence = 0;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_clearPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_spawnPso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_updatePso;

	// 毎フレームのデータ（CPU経路の粒・新しく出すGPUの粒・定数）を置くリング。
	// 書いたフレームのFenceを覚え、GPUがそこまで終えた所から使い回す。
	Microsoft::WRL::ComPtr<ID3D12Resource> m_uploadBuffer;
	std::uint8_t* m_uploadCpu = nullptr;
	std::size_t m_uploadSize = 0;
	std::size_t m_uploadHead = 0;
	std::size_t m_uploadUsed = 0;
	struct UploadSegment { std::uint64_t fence = 0; std::size_t bytes = 0; };
	std::deque<UploadSegment> m_uploadSegments;
	std::uint64_t m_currentFence = 0;
	std::size_t m_segmentBytes = 0;
	std::uint64_t m_frameSerial = 0;

	// 今どの PSO を積んでいるか（同じなら積み直さない）。
	int m_boundGraphics = -1;
	bool m_spriteStateDirty = false;

	std::vector<std::unique_ptr<GpuPool>> m_pools;

	Stats m_stats{};
	Stats m_lastStats{};
};
