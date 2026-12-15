#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"

#include <wrl.h>
#include <d3d12.h>
#include <array>
#include <cstdint>

// ゲームプレイ用の日向判定を GPU で行うパス。
//
// 描画がライティングで使っているシャドウマップを、判定点のぶんだけ引く。
// 影のサンプリング関数は DeferredShadowSampling.hlsli を描画と共有しているので、
// 「見た目は日陰なのに判定は日向」という食い違いが原理的に起きない。
//
// 結果は GPU->CPU の読み戻しなので数フレーム遅れる。
// フレームごとのリングを持ち、GPU が書き終わったスロットのうち
// 最も新しいものを読むことで、待ちを発生させずに最短の遅延で取り出す。
class ENGINECORE_API ShadowQueryPass
{
public:
	bool Init(ID3D12Device* device);
	void Term();

	bool IsReady() const { return m_rootSig && m_pso && m_resultBuffer; }

	// シャドウマップを描き終わった後に呼ぶ。
	// points が空なら何もせず false を返す。
	bool Dispatch(
		ID3D12GraphicsCommandList* cmd,
		const RuntimeShadowQuery::Point* points,
		uint32_t pointCount,
		float sunAboveHorizon,
		D3D12_GPU_DESCRIPTOR_HANDLE shadowMapSrv,
		D3D12_GPU_DESCRIPTOR_HANDLE pointShadowMapSrv,
		D3D12_GPU_VIRTUAL_ADDRESS cameraCbAddress,
		D3D12_GPU_VIRTUAL_ADDRESS lightCbAddress,
		uint64_t frameIndex);

	// GPU が書き終わっているスロットのうち最新のものを読む。
	// 読めたら true。outFrameIndex は Dispatch 時に渡したフレーム番号。
	bool TryFetchResults(
		RuntimeShadowQuery::Result* outResults,
		uint32_t& outCount,
		uint64_t& outFrameIndex);

	const char* GetLastError() const { return m_lastError; }

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	// Dx12Device::GetFrameCount() と同じ。ヘッダ依存を増やさないため定数で持つ。
	static constexpr uint32_t kSlotCount = 4;

	struct Slot
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> upload;    // 判定点
		Microsoft::WRL::ComPtr<ID3D12Resource> readback;  // 結果
		// このスロットへ書いたコマンドが完了したとみなせるフェンス値。
		uint64_t fenceValue = 0;
		uint32_t count = 0;
		uint64_t frameIndex = 0;
		bool pending = false;
	};

	bool CreateRootSignature(ID3D12Device* device);
	bool CreatePipelineState(ID3D12Device* device);
	bool CreateBuffers(ID3D12Device* device);

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	ShaderReloadHandle m_shaderReload;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	// GPU 側の書き込み先。ここから各スロットの readback へコピーする。
	Microsoft::WRL::ComPtr<ID3D12Resource> m_resultBuffer;
	D3D12_RESOURCE_STATES m_resultState = D3D12_RESOURCE_STATE_COMMON;

	std::array<Slot, kSlotCount> m_slots{};
	uint32_t m_writeSlot = 0;

	const char* m_lastError = "";
};
