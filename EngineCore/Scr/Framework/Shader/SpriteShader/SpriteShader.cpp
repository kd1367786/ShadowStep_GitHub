#include "Pch.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "SpriteShader.h"

// gSrvAllocator は Texture.cpp 側で用意されている想定
extern DescriptorAllocator gSrvAllocator;

using namespace DirectX;
using Microsoft::WRL::ComPtr;

bool SpriteShader::Init()
{
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	if (!CreateRootSignature()) return false;
	if (!CreatePipelineState()) return false;

	const uint32_t frameCount = Dx12Device::GetFrameCount();
	const size_t cbElements = static_cast<size_t>(frameCount) * static_cast<size_t>(kMaxSpritesPerFrame);
	if (!m_cbSprite.Init(dev, cbElements)) return false;

	// VB: 9-sliceでは1スプライトを最大9分割してUVを変えて描く。
	// 同じUpload領域を毎Draw上書きすると、GPU実行時に前のDrawまで最後のUVになるため、
	// frameIndex + drawIndex ごとに4頂点ずつ専用スロットを確保する。
	{
		const size_t vertexCount = static_cast<size_t>(frameCount) * static_cast<size_t>(kMaxSpritesPerFrame) * static_cast<size_t>(kMaxVerticesPerDraw);
		const size_t bufferBytes = sizeof(Vertex) * vertexCount;

		D3D12_HEAP_PROPERTIES heapProp{};
		heapProp.Type = D3D12_HEAP_TYPE_UPLOAD;

		D3D12_RESOURCE_DESC resDesc{};
		resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		resDesc.Width = bufferBytes;
		resDesc.Height = 1;
		resDesc.DepthOrArraySize = 1;
		resDesc.MipLevels = 1;
		resDesc.Format = DXGI_FORMAT_UNKNOWN;
		resDesc.SampleDesc.Count = 1;
		resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		if (FAILED(dev->CreateCommittedResource(
			&heapProp,
			D3D12_HEAP_FLAG_NONE,
			&resDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(&m_vertexBuffer))))
		{
			return false;
		}

		D3D12_RANGE readRange{ 0, 0 };
		if (FAILED(m_vertexBuffer->Map(0, &readRange, reinterpret_cast<void**>(&m_mappedVertices))))
		{
			m_mappedVertices = nullptr;
			return false;
		}

		for (size_t i = 0; i < vertexCount; i += kMaxVerticesPerDraw)
		{
			m_mappedVertices[i + 0].Pos = { -0.5f,  0.5f, 0.0f }; m_mappedVertices[i + 0].UV = { 0.0f, 0.0f };
			m_mappedVertices[i + 1].Pos = {  0.5f,  0.5f, 0.0f }; m_mappedVertices[i + 1].UV = { 1.0f, 0.0f };
			m_mappedVertices[i + 2].Pos = { -0.5f, -0.5f, 0.0f }; m_mappedVertices[i + 2].UV = { 0.0f, 1.0f };
			m_mappedVertices[i + 3].Pos = {  0.5f, -0.5f, 0.0f }; m_mappedVertices[i + 3].UV = { 1.0f, 1.0f };
		}

		m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
		m_vbView.StrideInBytes = sizeof(Vertex);
		m_vbView.SizeInBytes = static_cast<UINT>(sizeof(Vertex) * 4u);
	}

	return true;
}

void SpriteShader::Term()
{
	if (m_vertexBuffer && m_mappedVertices)
	{
		m_vertexBuffer->Unmap(0, nullptr);
		m_mappedVertices = nullptr;
	}
	m_vertexBuffer.Reset();
	m_cbSprite.Term();
	m_nineSlicePso.Reset();
	m_nineSliceRootSig.Reset();
	m_additivePso.Reset();
	m_pso.Reset();
	m_rootSig.Reset();
	m_nineSliceSampling = false;
}

void SpriteShader::Draw(const Texture& tex, const DirectX::XMFLOAT4* rect, const DirectX::XMFLOAT4* color)
{
	XMMATRIX world = XMMatrixIdentity();
	Draw(tex, rect, color, world);
}

void SpriteShader::Draw(const Texture& tex, const DirectX::XMFLOAT4* rect, const DirectX::XMFLOAT4* color, const DirectX::XMMATRIX& world)
{
	const DirectX::XMFLOAT4 uv(0.0f, 0.0f, 1.0f, 1.0f);
	DrawRegion(tex, rect, &uv, color, world);
}

void SpriteShader::DrawRegion(const Texture& tex, const DirectX::XMFLOAT4* rect, const DirectX::XMFLOAT4* uvRect, const DirectX::XMFLOAT4* color, const DirectX::XMMATRIX& world)
{
	DrawRegionVfx(
		tex, rect, uvRect, color, world,
		false,
		0, 0.0f, 3.0f, 1.0f,
		DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f));
}

void SpriteShader::DrawRegionVfx(
	const Texture& tex,
	const DirectX::XMFLOAT4* rect,
	const DirectX::XMFLOAT4* uvRect,
	const DirectX::XMFLOAT4* color,
	const DirectX::XMMATRIX& world,
	bool alphaFromLuminance,
	int effectShaderMode,
	float effectShaderStrength,
	float effectShaderParam0,
	float effectShaderParam1,
	const DirectX::XMFLOAT4& effectShaderColor)
{
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	// 画面サイズ
	// 2D は高さ 720 の仮想キャンバスで扱い、実解像度へ拡大して描く（Sprite2DCanvas.h）。
	const float width = Sprite2DCanvas::Width();
	const float height = Sprite2DCanvas::Height();

	// 画面中心が原点の Ortho
	XMMATRIX ortho = XMMatrixOrthographicOffCenterLH(
		-width * 0.5f, width * 0.5f,
		-height * 0.5f, height * 0.5f,
		0.0f, 1.0f);

	// ========== サイズ決定 ==========
	float w = 100.0f;
	float h = 100.0f;

	// テクスチャサイズ
	uint32_t texW = 0, texH = 0;
	tex.GetSize(texW, texH);
	if (texW > 0 && texH > 0)
	{
		w = static_cast<float>(texW);
		h = static_cast<float>(texH);
	}

	// rect は DrawTex / SpriteRenderer の 2D ローカル矩形として扱う。
	// x,y は中心位置のオフセット、z,w はサイズ。
	float offsetX = 0.0f;
	float offsetY = 0.0f;
	if (rect)
	{
		offsetX = rect->x;
		offsetY = rect->y;
		if (rect->z > 0.0f) w = rect->z;
		if (rect->w > 0.0f) h = rect->w;
	}

	if (w <= 0.0f || h <= 0.0f || !std::isfinite(w) || !std::isfinite(h)) return;

	// CB / VB は「フレーム内の Draw 回数」でスロットを分ける。
	const uint32_t frameIndex = Dx12Device::Instance().GetFrameIndex();
	const uint32_t localIndex = m_drawIndex++;
	if (localIndex >= kMaxSpritesPerFrame)
	{
		// 最後のスロットを使い回すと、同一フレーム内の他の文字やSpriteまで
		// UV/CBが壊れて見える。上限超過分は描かずに安全に捨てる。
		return;
	}

	const size_t cbIndex = ConstantBuffer<SpriteCB>::CalcFrameElementIndex(
		frameIndex, kMaxSpritesPerFrame, localIndex);

	const float u0 = uvRect ? std::clamp(uvRect->x, 0.0f, 1.0f) : 0.0f;
	const float v0 = uvRect ? std::clamp(uvRect->y, 0.0f, 1.0f) : 0.0f;
	const float u1 = uvRect ? std::clamp(uvRect->z, 0.0f, 1.0f) : 1.0f;
	const float v1 = uvRect ? std::clamp(uvRect->w, 0.0f, 1.0f) : 1.0f;

	if (m_mappedVertices)
	{
		const size_t vertexSlot = (static_cast<size_t>(frameIndex) * static_cast<size_t>(kMaxSpritesPerFrame) + static_cast<size_t>(localIndex)) * static_cast<size_t>(kMaxVerticesPerDraw);
		Vertex* vertices = m_mappedVertices + vertexSlot;
		vertices[0].Pos = { -0.5f,  0.5f, 0.0f }; vertices[0].UV = { u0, v0 };
		vertices[1].Pos = {  0.5f,  0.5f, 0.0f }; vertices[1].UV = { u1, v0 };
		vertices[2].Pos = { -0.5f, -0.5f, 0.0f }; vertices[2].UV = { u0, v1 };
		vertices[3].Pos = {  0.5f, -0.5f, 0.0f }; vertices[3].UV = { u1, v1 };
	}

	// ユニットクワッドなので、ここで「表示サイズ」→「2Dローカル位置」→ world → ortho の順で変換
	const XMMATRIX autoTransform = XMMatrixScaling(w, h, 1.0f) * XMMatrixTranslation(offsetX, offsetY, 0.0f);
	const XMMATRIX worldProj = XMMatrixTranspose(autoTransform * world * ortho);

	SpriteCB cb{};
	XMStoreFloat4x4(&cb.WorldProj, worldProj);
	cb.Color = color ? *color : XMFLOAT4(1, 1, 1, 1);
	cb.VfxParams0 = XMFLOAT4(
		alphaFromLuminance ? 1.0f : 0.0f,
		100.0f + static_cast<float>((std::clamp)(effectShaderMode, 0, 5)),
		(std::clamp)(std::isfinite(effectShaderStrength) ? effectShaderStrength : 1.0f, 0.0f, 1.0f),
		std::isfinite(effectShaderParam0) ? effectShaderParam0 : 3.0f);
	cb.VfxParams1 = XMFLOAT4(
		std::isfinite(effectShaderParam1) ? effectShaderParam1 : 1.0f,
		0.0f, 0.0f, 0.0f);
	cb.VfxEffectColor = effectShaderColor;
	if (!std::isfinite(cb.VfxEffectColor.x) || !std::isfinite(cb.VfxEffectColor.y) ||
		!std::isfinite(cb.VfxEffectColor.z) || !std::isfinite(cb.VfxEffectColor.w))
	{
		cb.VfxEffectColor = XMFLOAT4(1, 1, 1, 1);
	}

	m_cbSprite.Update(cb, cbIndex);
	cmd->SetGraphicsRootConstantBufferView(0, m_cbSprite.GetGpuAddress(cbIndex));

	D3D12_GPU_DESCRIPTOR_HANDLE texHandle = tex.GetSrvGpuHandle();
	if (texHandle.ptr == 0) return;
	cmd->SetGraphicsRootDescriptorTable(1, texHandle);

	D3D12_VERTEX_BUFFER_VIEW vb = m_vbView;
	const size_t vertexSlot = (static_cast<size_t>(frameIndex) * static_cast<size_t>(kMaxSpritesPerFrame) + static_cast<size_t>(localIndex)) * static_cast<size_t>(kMaxVerticesPerDraw);
	vb.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress() + static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(vertexSlot * sizeof(Vertex));
	vb.SizeInBytes = static_cast<UINT>(sizeof(Vertex) * 4u);
	cmd->IASetVertexBuffers(0, 1, &vb);
	cmd->DrawInstanced(4, 1, 0, 0);
}

void SpriteShader::DrawTex(const Texture& tex, float x, float y, float w, float h, const DirectX::XMFLOAT4* color)
{
	DirectX::XMFLOAT4 rect(x, y, w, h);
	Draw(tex, &rect, color);
}

bool SpriteShader::CreateRootSignature()
{
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	RootSignatureBuilder normal;
	normal.AddCBV(0, D3D12_SHADER_VISIBILITY_ALL)
		.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL);
	if (!normal.Build(dev, m_rootSig)) return false;

	// Nine-sliceはUI Atlasと同じ扱い。線形補間は維持するがMipだけLOD0へ固定する。
	RootSignatureBuilder nineSlice;
	nineSlice.AddCBV(0, D3D12_SHADER_VISIBILITY_ALL)
		.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
		.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL,
			0, 1, D3D12_COMPARISON_FUNC_ALWAYS, 0.0f, 0.0f);
	return nineSlice.Build(dev, m_nineSliceRootSig);
}

bool SpriteShader::CreatePipelineState()
{
	auto* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	ComPtr<ID3DBlob> vsBlob;
	ComPtr<ID3DBlob> psBlob;

	// VS
	{
#include "Framework/Shader/SpriteShader/Sprite_VS.shaderInc"
		ID3DBlob* pVS = nullptr;
		const SIZE_T vsSize = sizeof(compiledBuffer);
		if (FAILED(D3DCreateBlob(vsSize, &pVS))) return false;
		std::memcpy(pVS->GetBufferPointer(), compiledBuffer, vsSize);
		vsBlob.Attach(pVS);
	}

	// PS
	{
#include "Framework/Shader/SpriteShader/Sprite_PS.shaderInc"
		ID3DBlob* pPS = nullptr;
		const SIZE_T psSize = sizeof(compiledBuffer);
		if (FAILED(D3DCreateBlob(psSize, &pPS))) return false;
		std::memcpy(pPS->GetBufferPointer(), compiledBuffer, psSize);
		psBlob.Attach(pPS);
	}

	D3D12_INPUT_ELEMENT_DESC layout[] =
	{
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, Pos),
		  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, offsetof(Vertex, UV),
		  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
	};

	GraphicsPipelineDesc d{};
	d.inputElements = layout;
	d.inputElementCount = _countof(layout);
	d.blendMode = BlendMode::Alpha;
	d.depthMode = DepthMode::ZDisable;   // 2D
	d.cullMode = D3D12_CULL_MODE_BACK;
	d.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), d, vsBlob.Get(), psBlob.Get(), m_pso)) return false;
	if (!CreateGraphicsPipelineState(dev, m_nineSliceRootSig.Get(), d, vsBlob.Get(), psBlob.Get(), m_nineSlicePso)) return false;

	// 光のエフェクト用の加算PSO。作れなくても通常の描画は続けられるので、失敗しても false にはしない。
	GraphicsPipelineDesc additive = d;
	additive.blendMode = BlendMode::AlphaAdditive;
	if (!CreateGraphicsPipelineState(dev, m_rootSig.Get(), additive, vsBlob.Get(), psBlob.Get(), m_additivePso))
		m_additivePso.Reset();
	return true;
}

void SpriteShader::SetAdditiveBlend(bool enabled)
{
	if (enabled && !m_additivePso) enabled = false;
	if (m_additiveBlend == enabled) return;
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	m_additiveBlend = enabled;
	if (m_nineSliceSampling)
	{
		// 9-slice 中は専用のルートシグネチャなので、先に通常へ戻してから切り替える。
		m_nineSliceSampling = false;
		cmd->SetGraphicsRootSignature(m_rootSig.Get());
	}
	cmd->SetPipelineState(enabled ? m_additivePso.Get() : m_pso.Get());
}


void SpriteShader::SetNineSliceSampling(bool enabled)
{
	if (m_nineSliceSampling == enabled) return;
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	m_nineSliceSampling = enabled;
	m_additiveBlend = false; // 9-slice の切り替えは通常の PSO へ戻す
	cmd->SetGraphicsRootSignature(enabled ? m_nineSliceRootSig.Get() : m_rootSig.Get());
	cmd->SetPipelineState(enabled ? m_nineSlicePso.Get() : m_pso.Get());
}

void SpriteShader::Begin()
{
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	// フレーム内の描画枚数カウンタをリセット
	m_drawIndex = 0;
	m_nineSliceSampling = false;
	m_additiveBlend = false;

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
	cmd->IASetVertexBuffers(0, 1, &m_vbView);

	// SRV ヒープをバインド
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
}

void SpriteShader::Rebind()
{
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	// Begin()との違いは m_drawIndex を戻さないこと。
	// パスの途中で独自PSO/独自SRVヒープを挟んだ後の復帰用。
	// ここでカウンタを0に戻すと、既にコマンドリストへ積んだ描画が参照している
	// CB/VBスロットを後続の描画が上書きしてしまい、先に積んだ絵まで崩れる。
	m_nineSliceSampling = false;
	m_additiveBlend = false;

	cmd->SetGraphicsRootSignature(m_rootSig.Get());
	cmd->SetPipelineState(m_pso.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
	cmd->IASetVertexBuffers(0, 1, &m_vbView);

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
}

void SpriteShader::End()
{
	// 特に何もしない
}
