#pragma once
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Graphics/Resources/ConstantBuffer.h"
#include "Framework/Graphics/Resources/RenderTarget.h"

class ENGINECORE_API PostProcessShader
{
public:
	struct PostCB
	{
		DirectX::XMFLOAT4 Params0;
		DirectX::XMFLOAT4 Params1;
		DirectX::XMFLOAT4 ScreenSize;
		DirectX::XMFLOAT4 Reserved;
		DirectX::XMFLOAT4 Params2;
		DirectX::XMFLOAT4 Params3;
		DirectX::XMFLOAT4 Params4;
		DirectX::XMFLOAT4 Params5;
	};

	struct ColorGradingSettings
	{
		float exposure = 1.0f;
		float contrast = 1.0f;
		float saturation = 1.0f;
		float temperature = 0.0f;
		float tint = 0.0f;
		float shadowLift = 0.0f;
		float shadowThreshold = 0.30f;
		DirectX::XMFLOAT3 lift = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
		DirectX::XMFLOAT3 gamma = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
		DirectX::XMFLOAT3 gain = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
	};

	// ゲーム側の演出（死亡時など）で、3Dシーンだけに掛ける色の変化。
	// Bloom合成の前段（3D → PostRT のコピー）で掛けるので、後から描く 2D / UI の色は変わらない。
	// 全部 0 なら何もしない。
	struct SceneGradeOverride
	{
		float desaturate = 0.0f;   // 0..1。1で白黒。
		float darken = 0.0f;       // 0..1。全体を暗くする。
		float vignette = 0.0f;     // 0..1。画面の縁から暗くする。
		float contrast = 0.0f;     // -0.9..2。0で変えない。
		DirectX::XMFLOAT3 tint = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
		float tintAmount = 0.0f;   // 0..1。明るさを保ったまま tint の色へ寄せる。
		// 0..1。暗転（1で完全な黒）。darken はリニア HDR の掛け算なので、強く光る所（草の照り返しなど）が
		// 暗い中に浮いて残る。fade はトーンマップ後に近い見た目の明るさで暗くするので、画面全体が揃って暗くなる。
		float fade = 0.0f;
	};
	void SetSceneGradeOverride(const SceneGradeOverride& grade) { m_sceneGrade = grade; }
	const SceneGradeOverride& GetSceneGradeOverride() const { return m_sceneGrade; }

	// 映画的な空気感（3Dシーンだけ。2D / UI には掛からない）。Copy_PS.hlsl で処理する。
	// 実写寄りのゲーム映像のように、レンズの色ずれ・フィルムの粒子・沈んだ彩度・
	// 暗部の青みと明部の暖色・乳白色に浮いた黒・周辺減光を足して「空気の層」を感じさせる。
	struct CinematicLookSettings
	{
		bool  enable = true;
		float chromaticAberration = 1.6f; // 画面の隅での色ずれ量（ピクセル, 1080p 基準）
		float grain = 0.045f;             // フィルムグレインの強さ。0 で無効
		float vignette = 0.20f;           // シーンだけの周辺減光（最終パスの減光に追加）
		float muted = 0.14f;              // 彩度を沈める量 0..1
		float splitTone = 0.55f;          // 暗部=青緑 / 明部=暖色 の寄せ量 0..1
		float blackHaze = 0.0035f;        // 黒を乳白色の空気色へ持ち上げる量（リニア値）
		DirectX::XMFLOAT3 hazeColor = DirectX::XMFLOAT3(0.62f, 0.70f, 0.80f);
	};
	void SetCinematicLook(const CinematicLookSettings& s) { m_cinematic = s; }
	const CinematicLookSettings& GetCinematicLook() const { return m_cinematic; }
	CinematicLookSettings& EditCinematicLook() { return m_cinematic; }

	PostProcessShader() = default;
	~PostProcessShader() = default;

	bool Init();
	void Term();

	// ポストエフェクト設定。
	void Draw(const Texture* srcTex, const DirectX::XMFLOAT4* params = nullptr);
	void DrawFinalToRtv(const Texture* srcTex, D3D12_CPU_DESCRIPTOR_HANDLE dstRtv, uint32_t outW, uint32_t outH, const DirectX::XMFLOAT4* params = nullptr);
	void DrawToRtv(const Texture* srcTex, D3D12_CPU_DESCRIPTOR_HANDLE dstRtv, uint32_t outW, uint32_t outH, const DirectX::XMFLOAT4* params = nullptr);

	void DrawToRtvSDR(const Texture* srcTex, D3D12_CPU_DESCRIPTOR_HANDLE dstRtv, uint32_t outW, uint32_t outH, const DirectX::XMFLOAT4* params = nullptr);

	void DrawBloom(const Texture* sceneTex);
	void DrawBrightBloom(const Texture* sceneTex);
	void DrawBrightBloom(const Texture* sceneTex, D3D12_CPU_DESCRIPTOR_HANDLE outRtv, UINT outW, UINT outH);

	void SetBloomParams(float threshold, float softKnee, float intensity, float blurScale)
	{
		m_threshold = threshold;
		m_softKnee = softKnee;
		m_intensity = intensity;
		m_blurScale = blurScale;
	}

	void SetFinalExposure(float exposure)
	{
		m_colorGrade.exposure = (exposure < 0.0f) ? 0.0f : exposure;
	}

	float GetFinalExposure() const
	{
		return m_colorGrade.exposure;
	}

	// 最終の色調補正の値。2D描画側で「トーンマップ後にこの色を出したい」時に逆算するのに使う。
	const ColorGradingSettings& GetColorGradingSettings() const
	{
		return m_colorGrade;
	}

	// --- 出力ディザ（バンディング対策）---
	// 最終出力を 8bit / 10bit へ丸める直前に、三角分布ノイズを 1LSB 幅で足す。
	// strength は LSB 単位。1.0 が標準、0 で無効。
	void SetOutputDitherStrength(float strength)
	{
		m_ditherStrength = (strength < 0.0f) ? 0.0f : ((strength > 2.0f) ? 2.0f : strength);
	}
	float GetOutputDitherStrength() const { return m_ditherStrength; }

	void SetColorGradingSettings(const ColorGradingSettings& settings);

	void SetColorGrading(float shadowLift, float shadowThreshold, float saturation, float contrast)
	{
		ColorGradingSettings s = m_colorGrade;
		s.shadowLift = shadowLift;
		s.shadowThreshold = shadowThreshold;
		s.saturation = saturation;
		s.contrast = contrast;
		SetColorGradingSettings(s);
	}

	void SetShadowLift(float shadowLift, float shadowThreshold = 0.30f)
	{
		ColorGradingSettings s = m_colorGrade;
		s.shadowLift = shadowLift;
		s.shadowThreshold = shadowThreshold;
		SetColorGradingSettings(s);
	}

	// 32x32x32 = 1024x32, 64x64x64 = 4096x64.
	void SetColorGradingLut(const Texture* lutTex, float intensity);

	// DX11 時代の BeginRT 相当の描画先設定。
	void BeginRit(const float clearColor[4] = nullptr);

	// DX11版の EndBright / Bloom 互換用。
	void EndBright(bool enableBloom = true);

	// StandardShader から呼び出す補助処理。
	D3D12_CPU_DESCRIPTOR_HANDLE GetSceneRtv() const { return m_rtScene.GetRtv(); }
	const Texture* GetSceneTex() const { return &m_texScene; }

	// 実行中にシェーダーファイルが保存された時に ShaderHotReload から呼ばれる。PSO だけを作り直す。
	bool ReloadPipelines();

private:
	bool EnsureSceneTargets();
	bool CreateRootSignature();
	bool CreatePipelineStates();
	bool EnsureBloomTargets(uint32_t sourceW = 0, uint32_t sourceH = 0);
	bool BuildMultiMipBloom(const Texture* sceneTex, const Texture* brightMaskTex, float sceneBrightStrength, float brightMaskStrength);

	static bool CompileFromFile(const std::wstring& path,
		const std::string& entry,
		const std::string& target,
		Microsoft::WRL::ComPtr<ID3DBlob>& outBlob);

	void SetSceneBrightStrength(float v) { m_sceneBrightStrength = v; }

private:
	float m_sceneBrightStrength = 0.0f; // シーン輝度の加算強度（0で無効）。

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	ShaderReloadHandle m_shaderReload;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoCopy;      // SDR 最終トーンマップを R8G8B8A8 バックバッファへ出力。
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoCopyR10;   // SDR 最終トーンマップを R10G10B10A2 バックバッファへ出力するフォールバック。
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoCopyHDR10; // HDR10 最終出力を R10G10B10A2 PQ/Rec.2020 バックバッファへ出力。
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoCopyHDR;   // HDR を R16G16B16A16_FLOAT ターゲットへコピー。
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoExtract;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoDownsample;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoBlur;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoCombine;

	ConstantBuffer<PostCB> m_cb;

	static constexpr uint32_t kBloomMipCount = 5;
	RenderTarget m_rtBloomMip[kBloomMipCount];
	Texture      m_texBloomMip[kBloomMipCount];
	uint32_t     m_bloomMipW[kBloomMipCount] = {};
	uint32_t     m_bloomMipH[kBloomMipCount] = {};


	uint32_t m_bloomW = 0;
	uint32_t m_bloomH = 0;
	bool m_brightUsed = false;
	uint32_t m_brightFrame = 0xFFFFFFFFu;

	float m_threshold = 0.85f;
	float m_softKnee = 0.50f;
	float m_intensity = 1.6f;    // 45.0f でおおよそ 1〜3 倍。
	float m_blurScale = 2.0f;    // 12.0f でおおよそ 2〜4 倍。

	ColorGradingSettings m_colorGrade{};
	SceneGradeOverride m_sceneGrade{};
	CinematicLookSettings m_cinematic{};
	uint32_t m_cinematicFrame = 0; // グレインを毎フレーム動かすための種
	void FillCinematicCB(PostCB& cb, uint32_t outW, uint32_t outH);
	// DrawBrightBloom から DrawToRtv へ逃げる時だけ、シーンの色の変化を掛ける。
	bool m_applySceneGradeToCopy = false;
	const Texture* m_colorGradingLutTex = nullptr;
	float m_colorGradingLutIntensity = 0.0f;
	float m_colorGradingLutSize = 0.0f;

	// 出力ディザの強さ（LSB 単位）。既定で有効。
	float m_ditherStrength = 1.0f;

	RenderTarget m_rtScene;
	Texture      m_texScene;
	uint32_t     m_sceneW = 0;
	uint32_t     m_sceneH = 0;

	D3D12_CPU_DESCRIPTOR_HANDLE m_restoreRtv{};
	D3D12_CPU_DESCRIPTOR_HANDLE m_restoreDsv{};
	bool m_hasRestoreTargets = false;


	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoAddBloom;

	static constexpr uint32_t kPostCBPerFrame = 64;

	uint32_t m_cbFrameBase = 0;
	uint32_t m_cbCursor = 0;
	uint32_t m_lastFrameIndex = 0xFFFFFFFFu;

	void BeginPostCBFrame()
	{
		const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
		if (frame != m_lastFrameIndex)
		{
			m_lastFrameIndex = frame;
			m_cbFrameBase = frame * kPostCBPerFrame;
			m_cbCursor = 0;

			m_cb.EnsureSize(m_cbFrameBase + kPostCBPerFrame);
		}
	}

	uint32_t PushPostCB(const PostCB& cb)
	{
		BeginPostCBFrame();

		uint32_t cursor = m_cbCursor;
		if (cursor >= kPostCBPerFrame)
		{
			cursor = kPostCBPerFrame - 1;
		}
		else
		{
			m_cbCursor = cursor + 1;
		}

		const uint32_t idx = m_cbFrameBase + cursor;
		m_cb.Update(cb, idx);
		return idx;
	}


};
