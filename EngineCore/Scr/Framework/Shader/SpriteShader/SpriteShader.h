#pragma once
#include "Pch.h"

class ENGINECORE_API SpriteShader
{
public:
	struct Vertex
	{
		DirectX::XMFLOAT3 Pos;
		DirectX::XMFLOAT2 UV;
	};

	struct SpriteCB
	{
		DirectX::XMFLOAT4X4 WorldProj;
		DirectX::XMFLOAT4   Color;
		// x: alphaFromLuminance, y: 100 + EffectShaderMode, z: strength, w: param0
		DirectX::XMFLOAT4   VfxParams0;
		// x: param1
		DirectX::XMFLOAT4   VfxParams1;
		DirectX::XMFLOAT4   VfxEffectColor;
	};

	SpriteShader() = default;
	~SpriteShader() = default;

	bool Init();
	void Term();

	void Begin();
	void End();

	// Sprite2Dパスの途中で独自のPSO/RootSignature/SRVヒープを使った後、
	// Sprite描画へ戻すために呼ぶ。Begin()と違い描画スロットのカウンタを戻さないので、
	// パスの途中で呼んでも既に積んだ描画が壊れない。
	void Rebind();

	// 9-slice中だけLOD0固定Samplerに切り替え、自動生成Mipから隣領域が混ざるのを防ぐ。
	void SetNineSliceSampling(bool enabled);

	// 光のエフェクト用の加算描画（SrcAlpha, One）に切り替える。
	// 下の絵を塗りつぶさず光だけを足す。使い終わったら false に戻すこと（Begin/Rebind でも戻る）。
	void SetAdditiveBlend(bool enabled);

	void Draw(
		const Texture& tex,
		const DirectX::XMFLOAT4* rect = nullptr,
		const DirectX::XMFLOAT4* color = nullptr);

	void Draw(
		const Texture& tex,
		const DirectX::XMFLOAT4* rect,
		const DirectX::XMFLOAT4* color,
		const DirectX::XMMATRIX& world);

	// rect: x,y = local center offset, z,w = local size.
	// uvRect: x,y = UV top-left, z,w = UV bottom-right.
	// 9-sliceや一部UVだけを描きたい場合に使う。
	void DrawRegion(
		const Texture& tex,
		const DirectX::XMFLOAT4* rect,
		const DirectX::XMFLOAT4* uvRect,
		const DirectX::XMFLOAT4* color,
		const DirectX::XMMATRIX& world);

	// PNG/TGA Flipbookなどの2D VFX用。通常Spriteと同じ2Dパスで、
	// RGB輝度Alpha化とEffect ShaderをCue単位で適用する。
	void DrawRegionVfx(
		const Texture& tex,
		const DirectX::XMFLOAT4* rect,
		const DirectX::XMFLOAT4* uvRect,
		const DirectX::XMFLOAT4* color,
		const DirectX::XMMATRIX& world,
		bool alphaFromLuminance,
		int effectShaderMode = 0,
		float effectShaderStrength = 1.0f,
		float effectShaderParam0 = 3.0f,
		float effectShaderParam1 = 1.0f,
		const DirectX::XMFLOAT4& effectShaderColor = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f));

	void DrawTex(
		const Texture& tex,
		float x, float y,
		float w, float h,
		const DirectX::XMFLOAT4* color = nullptr);

private:
	// StringRenderは1文字ずつ、グラデーション時はさらに分割して描く。
	// 上限超過時に最後のVB/CBスロットを上書きすると別の文字まで崩れるため、
	// 余裕を増やしつつ、1Drawで実際に使う4頂点だけを確保する。
	static constexpr uint32_t kMaxSpritesPerFrame = 16384;
	static constexpr uint32_t kMaxVerticesPerDraw = 4;
	uint32_t m_drawIndex = 0;

	bool CreateRootSignature();
	bool CreatePipelineState();

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_nineSliceRootSig;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_nineSlicePso;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_additivePso;
	bool m_nineSliceSampling = false;
	bool m_additiveBlend = false;

	ConstantBuffer<SpriteCB> m_cbSprite;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer;
	D3D12_VERTEX_BUFFER_VIEW               m_vbView{};
	Vertex*                                m_mappedVertices = nullptr;
};
