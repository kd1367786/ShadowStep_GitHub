#pragma once

#include "Pch.h"

#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <string>
#include <cstdint>

#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

namespace HRShader
{
	// HotReload DLL側だけで使える、全画面2Dシェーダー用の軽量基盤。
	// EngineCoreのShaderManagerへ追加せず、.hlsl ファイルを実行時に読んでコンパイルする。
	// パスはプロジェクトルートからの相対（例: "HotReloadSamplePlugin/Scr/Game/Shader/Foo_PS.hlsl"）。
	class FullscreenShader2D final
	{
	public:
		struct BuildDesc
		{
			const char* name = "HotReloadFullscreenShader2D";
			const char* vertexShaderFile = nullptr; // nullptrなら標準フルスクリーン三角形VS（FullscreenTriangle_VS.hlsl）を使う
			const char* pixelShaderFile = nullptr;
			const char* vertexEntry = "main";
			const char* pixelEntry = "main";
			const char* vertexTarget = "vs_5_0";
			const char* pixelTarget = "ps_5_0";
			DXGI_FORMAT rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
			// trueにすると t0 のテクスチャと s0 のサンプラーをRootSignatureへ足す。
			// オフスクリーンへ描いた2D UIを読み直して加工する用途で使う。
			bool useTexture = false;
			// 1フレームの中で何回 Draw するか。定数バッファはフレームごとに1枠しか無いと、
			// 同じフレームで2回目に書いた値が1回目の描画にも使われてしまう（GPUが読むのは後）。
			// 複数のものを別々の値で描く時は、その最大数を入れる。
			uint32_t maxDrawsPerFrame = 1;
			// true なら定数バッファを DrawConstantsEx の大きさで確保する。
			bool extendedConstants = false;
		};

		struct DrawConstants
		{
			DirectX::XMFLOAT4 data0{ 0,0,0,0 };
			DirectX::XMFLOAT4 data1{ 0,0,0,0 };
			DirectX::XMFLOAT4 data2{ 0,0,0,0 };
			DirectX::XMFLOAT4 data3{ 0,0,0,0 };
			DirectX::XMFLOAT4 data4{ 0,0,0,0 };
			DirectX::XMFLOAT4 color0{ 1,1,1,1 };
			DirectX::XMFLOAT4 color1{ 1,1,1,1 };
			DirectX::XMFLOAT4 color2{ 0,0,0,1 };
			DirectX::XMFLOAT4 color3{ 1,1,1,1 };
			DirectX::XMFLOAT4 color4{ 1,1,1,1 };
			DirectX::XMFLOAT4 color5{ 0,0,0,1 };
		};

		// DrawConstants の後ろへ汎用の枠を足したもの。DrawConstants は他のシェーダーが
		// 並びと大きさを前提にしているので、足りない時はこちらを使う（BuildDesc.extendedConstants）。
		struct DrawConstantsEx
		{
			DrawConstants base;
			DirectX::XMFLOAT4 extra[12]{};
		};

		FullscreenShader2D() = default;
		~FullscreenShader2D();

		FullscreenShader2D(const FullscreenShader2D&) = delete;
		FullscreenShader2D& operator=(const FullscreenShader2D&) = delete;

		bool Init(const BuildDesc& desc);
		void Term();
		bool IsReady() const { return m_ready; }
		const std::string& GetLastError() const { return m_lastError; }

		void Draw(const DrawConstants& constants);

		// useTexture でビルドした時用。srvHeap をバインドしてから t0 へ srv を差す。
		void DrawWithTexture(const DrawConstants& constants,
			ID3D12DescriptorHeap* srvHeap,
			D3D12_GPU_DESCRIPTOR_HANDLE srv);
		// extendedConstants でビルドした時用。
		void DrawWithTexture(const DrawConstantsEx& constants,
			ID3D12DescriptorHeap* srvHeap,
			D3D12_GPU_DESCRIPTOR_HANDLE srv);

		// Sprite2Dパス中に独自PSOを使った後、後続のcmp_SpriteRendererが壊れないように
		// SpriteShader互換のRootSignature/PSOへ戻す。SpriteShader::Begin()は呼ばないため、
		// 既に記録済みのスプライト用CB/VBスロットをリセットしない。
		static void RestoreSpriteCompatibleState();

		static bool CompileShader(const char* name,
			const char* source,
			const char* entry,
			const char* target,
			Microsoft::WRL::ComPtr<ID3DBlob>& outBlob,
			std::string& outError);
		// relativePath の .hlsl を探して読み込み、CompileShader に渡す。
		static bool CompileShaderFromFile(const char* name,
			const char* relativePath,
			const char* entry,
			const char* target,
			Microsoft::WRL::ComPtr<ID3DBlob>& outBlob,
			std::string& outError);

		// BuildDesc の name / シェーダーファイルで Init した時と同じ条件のコンパイルを、
		// バックグラウンドで先に済ませてキャッシュへ入れる（初めて描く瞬間に固まらないように）。
		static void PrewarmAsync(const BuildDesc& desc);
		// このプラグインの全画面2Dシェーダーをまとめて PrewarmAsync する。プラグイン読み込み時に1回呼ぶ。
		static void PrewarmKnownShadersAsync();

	private:
		bool CreateRootSignature();
		bool CreatePipelineState(const BuildDesc& desc);
		// シェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
		bool ReloadPipelines();
		// 今回の描画で使う定数バッファの枠へ書き込み、そのGPUアドレスを返す。
		D3D12_GPU_VIRTUAL_ADDRESS WriteConstants(const DrawConstants& constants);
		D3D12_GPU_VIRTUAL_ADDRESS WriteConstants(const DrawConstantsEx& constants);
		size_t NextConstantSlot();
		void IssueTextureDraw(D3D12_GPU_VIRTUAL_ADDRESS cbAddress, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE srv);

		bool m_ready = false;
		bool m_useTexture = false;
		std::string m_name = "HotReloadFullscreenShader2D";
		std::string m_lastError;

		Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
		ConstantBuffer<DrawConstants> m_cb;
		ConstantBuffer<DrawConstantsEx> m_cbEx;
		bool m_extendedConstants = false;
		// ホットリロードで同じ設定のまま PSO を作り直すために持っておく（文字列は静的なものを渡す前提）。
		BuildDesc m_desc{};
		ShaderReloadHandle m_shaderReload;
		uint32_t m_maxDrawsPerFrame = 1;
		uint32_t m_lastFrameIndex = UINT32_MAX;
		uint32_t m_drawInFrame = 0;
	};
}
