#include "Pch.h"
#include "Scr/Common/Shader/ModelCapture/ModelCaptureRenderer.h"

#include "Framework/Graphics/Device/Sprite2DPassTarget.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
	constexpr const char* kModelCaptureShaderPath = "HotReloadSamplePlugin/Scr/Common/Shader/ModelCapture/ModelCapture.hlsl";

	bool CreateCapturePso(ID3D12Device* dev, ID3D12RootSignature* rootSig, ID3DBlob* vs, ID3DBlob* ps,
		ComPtr<ID3D12PipelineState>& out)
	{
		static const D3D12_INPUT_ELEMENT_DESC layout[] =
		{
			{ "POSITION",     0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "NORMAL",       0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "COLOR",        0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD",     0, DXGI_FORMAT_R32G32_FLOAT,       0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TANGENT",      0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT,  0, 64, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "BLENDWEIGHT",  0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 80, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		};
		static_assert(sizeof(SimpleVertex) == 96, "ModelCapture input layout must match SimpleVertex");

		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = rootSig;
		pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
		pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
		pso.InputLayout = { layout, _countof(layout) };

		pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
		pso.RasterizerState.DepthClipEnable = TRUE;
		pso.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		pso.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		pso.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;

		D3D12_RENDER_TARGET_BLEND_DESC rt{};
		rt.BlendEnable = FALSE;
		rt.LogicOpEnable = FALSE;
		rt.SrcBlend = D3D12_BLEND_ONE;
		rt.DestBlend = D3D12_BLEND_ZERO;
		rt.BlendOp = D3D12_BLEND_OP_ADD;
		rt.SrcBlendAlpha = D3D12_BLEND_ONE;
		rt.DestBlendAlpha = D3D12_BLEND_ZERO;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		rt.LogicOp = D3D12_LOGIC_OP_NOOP;
		rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		pso.BlendState.RenderTarget[0] = rt;

		pso.DepthStencilState.DepthEnable = TRUE;
		pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
		pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
		pso.DepthStencilState.StencilEnable = FALSE;

		pso.SampleMask = UINT_MAX;
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.NumRenderTargets = 1;
		pso.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
		pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
		pso.SampleDesc.Count = 1;

		return SUCCEEDED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out)));
	}

	const Texture* ResolveAlbedo(const ModelData::MeshPart& part)
	{
		const Texture* tex = part.material.GetBaseColorTexture();
		if (tex && tex->GetSrvGpuHandle().ptr != 0) return tex;
		if (part.texture.GetSrvGpuHandle().ptr != 0) return &part.texture;
		return nullptr;
	}

	// スキン込みでモデルの頂点をワールドへ出す。枠を測る時だけ使う。
	template <class Fn>
	void ForEachPosedVertex(const ModelWork& model, Fn&& fn)
	{
		const auto& parts = model.GetMeshParts();
		const auto& worlds = model.GetMeshWorlds();
		const auto& bones = model.GetSkinMatrices();
		const size_t count = (std::min)(parts.size(), worlds.size());
		for (size_t i = 0; i < count; ++i)
		{
			const auto& part = parts[i];
			const XMMATRIX world = XMLoadFloat4x4(&worlds[i]);
			const auto& verts = part.mesh.GetCpuVertices();
			// 頂点が多い時は間引いて測る。枠だけ分かればよい。
			const size_t step = (std::max<size_t>)(verts.size() / 4000, 1);
			for (size_t v = 0; v < verts.size(); v += step)
			{
				const SimpleVertex& sv = verts[v];
				XMVECTOR p = XMVectorSet(sv.position.x, sv.position.y, sv.position.z, 1.0f);
				if (part.skinned && !bones.empty())
				{
					const uint32_t idx[4]{ sv.boneIndex.x, sv.boneIndex.y, sv.boneIndex.z, sv.boneIndex.w };
					const float w[4]{ sv.boneWeight.x, sv.boneWeight.y, sv.boneWeight.z, sv.boneWeight.w };
					XMVECTOR acc = XMVectorZero();
					for (int k = 0; k < 4; ++k)
					{
						if (w[k] <= 0.0f || idx[k] >= bones.size()) continue;
						acc = XMVectorAdd(acc, XMVectorScale(XMVector4Transform(p, XMLoadFloat4x4(&bones[idx[k]])), w[k]));
					}
					p = XMVectorSetW(acc, 1.0f);
				}
				fn(XMVector4Transform(p, world));
			}
		}
	}

	XMVECTOR ViewForward(float yawDeg, float pitchDeg)
	{
		// yaw 0 で -Z 側から +Z を見る（モデルの正面）。
		const float yaw = XMConvertToRadians(yawDeg);
		const float pitch = XMConvertToRadians(pitchDeg);
		return XMVector3Normalize(XMVectorSet(
			-std::sin(yaw) * std::cos(pitch),
			-std::sin(pitch),
			std::cos(yaw) * std::cos(pitch),
			0.0f));
	}
}

namespace HRShader
{
	ModelCaptureRenderer::~ModelCaptureRenderer()
	{
		Term();
	}

	bool ModelCaptureRenderer::CreatePipeline()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) { m_lastError = "Dx12Device is not ready"; return false; }

		RootSignatureBuilder rs;
		rs.AddCBV(0, D3D12_SHADER_VISIBILITY_ALL);
		rs.AddCBV(1, D3D12_SHADER_VISIBILITY_VERTEX);
		rs.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL);
		rs.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_WRAP,
			D3D12_TEXTURE_ADDRESS_MODE_WRAP,
			D3D12_TEXTURE_ADDRESS_MODE_WRAP,
			D3D12_SHADER_VISIBILITY_PIXEL);
		if (!rs.Build(dev, m_rootSig)) { m_lastError = "Create capture root signature failed"; return false; }

		if (!CreatePso()) return false;
		m_shaderReload = ShaderHotReload::Instance().Register("ModelCapture", [this]() { return ReloadPipelines(); });

		const size_t frames = Dx12Device::GetFrameCount();
		if (!m_partCb.Init(dev, frames * kMaxParts) || !m_boneCb.Init(dev, frames))
		{
			m_lastError = "Create capture constant buffers failed";
			return false;
		}
		return true;
	}

	bool ModelCaptureRenderer::CreatePso()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev || !m_rootSig) { m_lastError = "Dx12Device / root signature is not ready"; return false; }

		ComPtr<ID3DBlob> vs;
		ComPtr<ID3DBlob> ps;
		if (!FullscreenShader2D::CompileShaderFromFile("ModelCapture", kModelCaptureShaderPath, "VSMain", "vs_5_0", vs, m_lastError)) return false;
		if (!FullscreenShader2D::CompileShaderFromFile("ModelCapture", kModelCaptureShaderPath, "PSMain", "ps_5_0", ps, m_lastError)) return false;
		if (!CreateCapturePso(dev, m_rootSig.Get(), vs.Get(), ps.Get(), m_pso))
		{
			m_lastError = "Create capture PSO failed";
			return false;
		}
		return true;
	}

	bool ModelCaptureRenderer::ReloadPipelines()
	{
		// 未使用（EnsureReady 前）なら何もしない。次に使う時に新しいシェーダーで作られる。
		if (!m_rootSig) return true;
		return CreatePso();
	}

	bool ModelCaptureRenderer::CreateTargets(uint32_t size)
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) { m_lastError = "Dx12Device is not ready"; return false; }

		static const FLOAT kTransparent[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		if (!m_color.Init(size, size, DXGI_FORMAT_R16G16B16A16_FLOAT, false, 1, 0, kTransparent))
		{
			m_lastError = "Create capture color target failed";
			return false;
		}

		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = size;
		desc.Height = size;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_D32_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
		D3D12_CLEAR_VALUE clear{};
		clear.Format = DXGI_FORMAT_D32_FLOAT;
		clear.DepthStencil.Depth = 1.0f;
		if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(&m_depth))))
		{
			m_lastError = "Create capture depth failed";
			return false;
		}

		D3D12_DESCRIPTOR_HEAP_DESC dsvHeap{};
		dsvHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
		dsvHeap.NumDescriptors = 1;
		if (FAILED(dev->CreateDescriptorHeap(&dsvHeap, IID_PPV_ARGS(&m_dsvHeap))))
		{
			m_lastError = "Create capture DSV heap failed";
			return false;
		}
		D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
		dsv.Format = DXGI_FORMAT_D32_FLOAT;
		dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
		dev->CreateDepthStencilView(m_depth.Get(), &dsv, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());

		// 読む側（全画面シェーダー）が差し替えるヒープ。1枠だけ持つ。
		D3D12_DESCRIPTOR_HEAP_DESC srvHeap{};
		srvHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		srvHeap.NumDescriptors = 1;
		srvHeap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		if (FAILED(dev->CreateDescriptorHeap(&srvHeap, IID_PPV_ARGS(&m_srvHeap))))
		{
			m_lastError = "Create capture SRV heap failed";
			return false;
		}
		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Texture2D.MipLevels = 1;
		dev->CreateShaderResourceView(m_color.GetResource(), &srv, m_srvHeap->GetCPUDescriptorHandleForHeapStart());
		m_srvGpu = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
		return true;
	}

	bool ModelCaptureRenderer::EnsureReady(uint32_t size)
	{
		size = std::clamp<uint32_t>(size, 128u, 4096u);
		if (m_ready && size == m_size) return true;

		Term();
		if (!CreatePipeline() || !CreateTargets(size))
		{
			Term();
			return false;
		}

		try { m_white = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath("Asset/Texture/white.png")); }
		catch (...) { m_white.reset(); }

		m_size = size;
		m_ready = true;
		m_hasImage = false;
		m_fitted = false;
		return true;
	}

	void ModelCaptureRenderer::Term()
	{
		m_shaderReload.Reset();
		// 描画中のフレームがまだ参照しているので、GPUが使い終わってから解放する。
		struct GpuObjects
		{
			ComPtr<ID3D12Resource> color;
			ComPtr<ID3D12Resource> depth;
			ComPtr<ID3D12DescriptorHeap> dsvHeap;
			ComPtr<ID3D12DescriptorHeap> srvHeap;
			ComPtr<ID3D12RootSignature> rootSig;
			ComPtr<ID3D12PipelineState> pso;
			ComPtr<ID3D12Resource> partCb;
			ComPtr<ID3D12Resource> boneCb;
		};
		auto objects = std::make_shared<GpuObjects>();
		objects->depth = std::move(m_depth);
		objects->dsvHeap = std::move(m_dsvHeap);
		objects->srvHeap = std::move(m_srvHeap);
		objects->rootSig = std::move(m_rootSig);
		objects->pso = std::move(m_pso);
		objects->partCb = m_partCb.DetachResource();
		objects->boneCb = m_boneCb.DetachResource();
		m_color.TermDeferred();
		m_srvGpu = {};
		m_ready = false;
		m_hasImage = false;
		m_size = 0;

		try
		{
			auto& device = Dx12Device::Instance();
			if (device.GetDevice()) device.DeferSharedRelease(std::move(objects), Dx12Device::GetFrameCount() + 1);
		}
		catch (...)
		{
			// 終了処理中などで渡せない時は、ここで解放される。
		}
	}

	void ModelCaptureRenderer::Fit(const ModelWork& model, const XMMATRIX& view)
	{
		XMVECTOR mn = XMVectorReplicate(FLT_MAX);
		XMVECTOR mx = XMVectorReplicate(-FLT_MAX);
		bool any = false;
		ForEachPosedVertex(model, [&](XMVECTOR world)
			{
				const XMVECTOR v = XMVector3TransformCoord(world, view);
				mn = XMVectorMin(mn, v);
				mx = XMVectorMax(mx, v);
				any = true;
			});
		if (!any)
		{
			// CPU側の頂点を持っていないモデルは、読み込み時の境界球で代わりに測る。
			const auto& data = model.GetData();
			if (!data || !(data->GetBoundsRadius() > 0.0f)) return;
			const XMFLOAT3& c = data->GetBoundsCenter();
			const float r = data->GetBoundsRadius();
			const XMVECTOR cv = XMVector3TransformCoord(XMLoadFloat3(&c), view);
			mn = XMVectorSubtract(cv, XMVectorReplicate(r));
			mx = XMVectorAdd(cv, XMVectorReplicate(r));
		}

		XMFLOAT3 lo{}, hi{};
		XMStoreFloat3(&lo, mn);
		XMStoreFloat3(&hi, mx);
		// アニメで少しはみ出しても切れないよう、余白を持たせる。
		const float half = (std::max)(hi.x - lo.x, hi.y - lo.y) * 0.5f * 1.14f;
		if (!(half > 1.0e-5f) || !std::isfinite(half)) return;
		m_fitCenter = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f };
		m_fitHalf = half;
		const float depthPad = (hi.z - lo.z) * 0.5f + half;
		m_fitNear = lo.z - depthPad;
		m_fitFar = hi.z + depthPad;
		m_fitted = true;
	}

	bool ModelCaptureRenderer::ProjectVertex(const ModelWork& model, size_t partIndex, size_t vertexIndex, XMFLOAT2& outUv) const
	{
		if (!m_hasLastViewProj) return false;
		const auto& parts = model.GetMeshParts();
		const auto& worlds = model.GetMeshWorlds();
		if (partIndex >= parts.size() || partIndex >= worlds.size()) return false;
		const auto& part = parts[partIndex];
		const auto& verts = part.mesh.GetCpuVertices();
		if (vertexIndex >= verts.size()) return false;

		const SimpleVertex& sv = verts[vertexIndex];
		XMVECTOR p = XMVectorSet(sv.position.x, sv.position.y, sv.position.z, 1.0f);
		const auto& bones = model.GetSkinMatrices();
		if (part.skinned && !bones.empty())
		{
			const uint32_t idx[4]{ sv.boneIndex.x, sv.boneIndex.y, sv.boneIndex.z, sv.boneIndex.w };
			const float w[4]{ sv.boneWeight.x, sv.boneWeight.y, sv.boneWeight.z, sv.boneWeight.w };
			XMVECTOR acc = XMVectorZero();
			for (int k = 0; k < 4; ++k)
			{
				if (w[k] <= 0.0f || idx[k] >= bones.size()) continue;
				acc = XMVectorAdd(acc, XMVectorScale(XMVector4Transform(p, XMLoadFloat4x4(&bones[idx[k]])), w[k]));
			}
			p = XMVectorSetW(acc, 1.0f);
		}
		p = XMVector4Transform(p, XMLoadFloat4x4(&worlds[partIndex]));
		XMFLOAT3 ndc{};
		XMStoreFloat3(&ndc, XMVector3TransformCoord(p, XMLoadFloat4x4(&m_lastViewProj)));
		if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y)) return false;
		outUv = { ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f };
		return true;
	}

	bool ModelCaptureRenderer::Render(const ModelWork& model, const View& viewParams, bool refit)
	{
		if (!m_ready) return false;
		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return false;

		// Sprite2D パスの外から呼ばれた時は描かない。戻り先が分からないため。
		D3D12_CPU_DESCRIPTOR_HANDLE passRtv{};
		uint32_t passW = 0, passH = 0;
		if (!Sprite2DPassTarget::Get(passRtv, passW, passH)) return false;

		const auto& parts = model.GetMeshParts();
		const auto& worlds = model.GetMeshWorlds();
		const size_t partCount = (std::min)({ parts.size(), worlds.size(), static_cast<size_t>(kMaxParts) });
		if (partCount == 0) return false;

		// カメラは原点を向き、正射影の範囲をビュー空間の枠で切る。
		const XMVECTOR forward = ViewForward(viewParams.yawDegrees, viewParams.pitchDegrees);
		const XMMATRIX view = XMMatrixLookToLH(XMVectorZero(), forward, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
		if (refit || !m_fitted) Fit(model, view);
		if (!m_fitted) return false;

		const XMMATRIX proj = XMMatrixOrthographicOffCenterLH(
			m_fitCenter.x - m_fitHalf, m_fitCenter.x + m_fitHalf,
			m_fitCenter.y - m_fitHalf, m_fitCenter.y + m_fitHalf,
			m_fitNear, m_fitFar);
		const XMMATRIX viewProj = view * proj;
		XMStoreFloat4x4(&m_lastViewProj, viewProj);
		m_hasLastViewProj = true;

		XMFLOAT3 light = viewParams.lightFrom;
		const XMVECTOR l = XMVector3Normalize(XMVectorSet(light.x, light.y, light.z, 0.0f));
		XMStoreFloat3(&light, l);

		const uint32_t frameIndex = Dx12Device::Instance().GetFrameIndex();

		BoneConstants bones{};
		const auto& skin = model.GetSkinMatrices();
		const size_t boneCount = (std::min)(skin.size(), static_cast<size_t>(kMaxBones));
		for (size_t i = 0; i < boneCount; ++i) bones.bones[i] = skin[i];
		for (size_t i = boneCount; i < kMaxBones; ++i) XMStoreFloat4x4(&bones.bones[i], XMMatrixIdentity());
		m_boneCb.Update(bones, frameIndex);

		// ---- 描画先を切り替える ----
		m_color.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_color.GetRtv();
		const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, &dsv);

		D3D12_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(m_size), static_cast<float>(m_size), 0.0f, 1.0f };
		cmd->RSSetViewports(1, &vp);
		D3D12_RECT sc{ 0, 0, static_cast<LONG>(m_size), static_cast<LONG>(m_size) };
		cmd->RSSetScissorRects(1, &sc);

		const FLOAT clear[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		m_color.Clear(clear, cmd);
		cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

		Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
		cmd->SetGraphicsRootSignature(m_rootSig.Get());
		cmd->SetPipelineState(m_pso.Get());
		cmd->SetGraphicsRootConstantBufferView(1, m_boneCb.GetGpuAddress(frameIndex));

		for (size_t i = 0; i < partCount; ++i)
		{
			const auto& part = parts[i];
			if (part.mesh.GetIndexCount() == 0) continue;

			const Texture* albedo = ResolveAlbedo(part);
			if (!albedo) albedo = m_white.get();
			if (!albedo || albedo->GetSrvGpuHandle().ptr == 0) continue;

			PartConstants pc{};
			pc.world = worlds[i];
			XMStoreFloat4x4(&pc.viewProj, viewProj);
			XMStoreFloat4x4(&pc.view, view);
			pc.lightView = { light.x, light.y, light.z, (part.skinned && boneCount > 0) ? 1.0f : 0.0f };
			pc.baseColor = part.material.GetBaseColorFactor();
			{
				const DirectX::XMFLOAT2 uvScale = part.material.GetTextureUvRegionScale();
				const DirectX::XMFLOAT2 uvOffset = part.material.GetTextureUvRegionOffset();
				pc.uvTransform = { uvScale.x, uvScale.y, uvOffset.x, uvOffset.y };
			}
			pc.colorKeep = { static_cast<int>(i) == viewParams.colorPart ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };

			const size_t slot = ConstantBuffer<PartConstants>::CalcFrameElementIndex(frameIndex, kMaxParts, static_cast<uint32_t>(i));
			m_partCb.Update(pc, slot);
			cmd->SetGraphicsRootConstantBufferView(0, m_partCb.GetGpuAddress(slot));
			cmd->SetGraphicsRootDescriptorTable(2, albedo->GetSrvGpuHandle());
			part.mesh.Draw(cmd);
		}

		// ---- 元へ戻す ----
		m_color.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		Sprite2DPassTarget::Restore(cmd);
		m_hasImage = true;
		return true;
	}
}
