#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Graphics/Resources/RenderTarget.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/EffectCompositeShader/EffectCompositeShader.h"

#include <d3d12.h>
#include <dxgi1_6.h>

#include <Effekseer.h>
#include <EffekseerRendererDX12.h>

#include <SimpleMath.h>

#include <string>
#include <unordered_map>
#include <vector>

// サンプル側のプロジェクト設定を変更しなくてもリンクできるよう、ここでライブラリを指定する。
// ビルド設定を整理したい場合は、プロジェクトのリンカー設定へ移してもよい。
// EffekseerSoundXAudio2 は音声機能を使う場合だけ有効化する。
#pragma comment(lib,"Effekseer.lib")
#pragma comment(lib,"EffekseerRendererDX12.lib")
#pragma comment(lib,"LLGI.lib")


class Camera;

/**
 * DirectX 12 用 Effekseer 管理クラス。
 *
 * - ID3D12Device / Queue / フレーム数は Dx12Device から取得する。
 * - Draw() は現在のコマンドリストへ記録するため、呼び出し前にレンダーターゲットを設定しておく。
 * - Effekseer は内部でディスクリプタヒープを変更するため、描画後にエンジン側ヒープを再バインドする。
 */
class ENGINECORE_API EffekseerManagerDX12 final
{
public:
	static EffekseerManagerDX12& Instance();

	EffekseerManagerDX12(const EffekseerManagerDX12&) = delete;
	EffekseerManagerDX12& operator=(const EffekseerManagerDX12&) = delete;

	// 描画先フォーマットを明示して初期化する。
	bool Init(int width, int height,
		DXGI_FORMAT renderTargetFormat,
		DXGI_FORMAT depthStencilFormat,
		int maxInstances = 8000);

	// 既存の呼び出し箇所を壊さないための互換オーバーロード。
	bool Init(int width, int height, int maxInstances = 8000)
	{
		return Init(width, height, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_D32_FLOAT, maxInstances);
	}
	void Term();

	void Update(float deltaSeconds);

	// エフェクトを事前にキャッシュへ読み込む。実行中のディスクアクセスや割り当てを抑えたい場合に使う。
	bool Preload(const std::string& fileName);
	// キャッシュ済みエフェクトを明示的に解放する。
	void Release(const std::string& fileName);

	// 現在バインド中のレンダーターゲットへ描画する互換経路。
	// Shader Mode付きEffekseerは出力RTVが不明なため通常描画へフォールバックする。
	void Draw(ID3D12GraphicsCommandList* cmd);

	// Default Effectは従来どおり一括描画し、Shader Mode付きEffectだけ専用RTへDrawHandleして
	// EffectCompositeShader経由でoutputRtvへCue単位に合成する。
	void Draw(ID3D12GraphicsCommandList* cmd,
		D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
		D3D12_CPU_DESCRIPTOR_HANDLE depthDsv);

	// エフェクトファイルを再生する。
	// - 推奨: "Asset/Effect/fire.efkefc" のような相対パスを渡す（そのまま使う）。
	// - 互換: ファイル名だけを渡した場合は Asset/Effect → Asset/Data/Effect の順で解決する。
	Effekseer::Handle Play(const std::string& fileName,
		const DirectX::SimpleMath::Vector3& pos,
		float uniformScale = 1.0f,
		const DirectX::SimpleMath::Vector3& rotationRad = { 0,0,0 },
		float speed = 1.0f);

	void Stop(Effekseer::Handle handle);
	void StopAll();

	bool Exists(Effekseer::Handle handle);
	void SetLocation(Effekseer::Handle handle, const DirectX::SimpleMath::Vector3& pos);
	void SetRotation(Effekseer::Handle handle, const DirectX::SimpleMath::Vector3& rotationRad);
	void SetScale(Effekseer::Handle handle, float uniformScale);
	void SetSpeed(Effekseer::Handle handle, float speed);

	// Cue側のEffect Shader設定。Default以外はDrawHandleで専用RTへ分離し、エンジン側で自動加工する。
	void SetEffectShaderParameters(Effekseer::Handle handle,
		int effectShaderMode,
		float strength,
		float param0,
		float param1,
		const DirectX::SimpleMath::Vector4& effectColor);

	bool IsInitialized() const { return m_initialized; }

private:
	EffekseerManagerDX12() = default;
	~EffekseerManagerDX12() = default;

	void UpdateCameraFromActive();
	void CleanupShaderEffectHandles();
	void RemoveShaderEffectHandle(Effekseer::Handle handle);
	bool BeginEffekseerCommandList(ID3D12GraphicsCommandList* cmd);
	void EndEffekseerCommandList();
	void RestoreEngineDescriptorHeap(ID3D12GraphicsCommandList* cmd);
	void SetRenderArea(ID3D12GraphicsCommandList* cmd) const;
	Effekseer::EffectRef GetOrLoadEffect(const std::string& fileName);
	static Effekseer::Matrix44 ToEfkMatrix(const DirectX::SimpleMath::Matrix& m);
	static std::u16string Utf8ToUtf16(const std::string& s);

private:
	bool m_initialized = false;

	Effekseer::ManagerRef m_manager;
	::EffekseerRenderer::RendererRef m_renderer;

	// DX12 コマンド記録用の補助オブジェクト。
	Effekseer::RefPtr<EffekseerRenderer::SingleFrameMemoryPool> m_memoryPool;
	Effekseer::RefPtr<EffekseerRenderer::CommandList>           m_commandList;

	// エフェクトキャッシュ（解決済みパス -> effect）。
	std::unordered_map<std::string, Effekseer::EffectRef> m_effectCache;

	// Shader Mode付きEffekseerだけ個別描画する。DefaultはEffekseer本来の一括Drawを維持する。
	std::unordered_map<Effekseer::Handle, EffectCompositeShader::Settings> m_effectShaderSettings;
	std::vector<Effekseer::Handle> m_effectShaderDrawOrder;
	RenderTarget m_effectShaderRT;
	Texture m_effectShaderTexture;
	EffectCompositeShader m_effectCompositeShader;
	bool m_effectCompositeReady = false;

	int m_width = 0;
	int m_height = 0;
};

// 互換用の旧既定エフェクトディレクトリ。新規配置は Asset/Effect/ を推奨。
#define EffekseerPath "Asset/Data/Effect/"
