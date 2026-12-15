#include "Pch.h"
#include "Scr/Common/Puppet2D/Puppet2DRenderer.h"

#include "Framework/Graphics/Device/Sprite2DPassTarget.h"
#include "Scr/Common/Puppet2D/Puppet2D.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr const char* kPuppetShaderPath = "HotReloadSamplePlugin/Scr/Common/Puppet2D/Puppet2D.hlsl";

	bool CreateUploadBuffer(ID3D12Device* dev, size_t bytes, ComPtr<ID3D12Resource>& out, uint8_t*& mapped)
	{
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_UPLOAD;
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = bytes;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&out)))) return false;
		D3D12_RANGE noRead{ 0, 0 };
		void* p = nullptr;
		if (FAILED(out->Map(0, &noRead, &p))) { out.Reset(); return false; }
		mapped = static_cast<uint8_t*>(p);
		return true;
	}

	// GPU がまだ読んでいるかもしれない資源を、使い終わってから手放す。
	void DeferRelease(std::shared_ptr<void> objects)
	{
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
}

namespace Puppet2D
{
	Renderer::~Renderer()
	{
		Term();
	}

	bool Renderer::CreatePipeline()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) { m_lastError = "Dx12Device is not ready"; return false; }

		RootSignatureBuilder rs;
		rs.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL);
		rs.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL);
		if (!rs.Build(dev, m_rootSig)) { m_lastError = "Create puppet root signature failed"; return false; }

		if (!CreatePso()) return false;
		m_shaderReload = ShaderHotReload::Instance().Register("Puppet2D", [this]() { return ReloadPipelines(); });
		return true;
	}

	bool Renderer::CreatePso()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev || !m_rootSig) { m_lastError = "Dx12Device / root signature is not ready"; return false; }

		ComPtr<ID3DBlob> vs, ps;
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("Puppet2D", kPuppetShaderPath, "VSMain", "vs_5_0", vs, m_lastError)) return false;
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("Puppet2D", kPuppetShaderPath, "PSMain", "ps_5_0", ps, m_lastError)) return false;

		static const D3D12_INPUT_ELEMENT_DESC layout[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "COLOR",    0, DXGI_FORMAT_R32_FLOAT,    0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		};
		static_assert(sizeof(GpuVertex) == 20, "Puppet2D input layout must match GpuVertex");

		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = m_rootSig.Get();
		pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
		pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
		pso.InputLayout = { layout, _countof(layout) };
		pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; // 反転（sx < 0）したパーツも描く
		pso.RasterizerState.DepthClipEnable = TRUE;

		// 乗算済みアルファで重ねる。
		D3D12_RENDER_TARGET_BLEND_DESC rt{};
		rt.BlendEnable = TRUE;
		rt.SrcBlend = D3D12_BLEND_ONE;
		rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
		rt.BlendOp = D3D12_BLEND_OP_ADD;
		rt.SrcBlendAlpha = D3D12_BLEND_ONE;
		rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		rt.LogicOp = D3D12_LOGIC_OP_NOOP;
		rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		pso.BlendState.RenderTarget[0] = rt;

		pso.DepthStencilState.DepthEnable = FALSE;
		pso.DepthStencilState.StencilEnable = FALSE;
		pso.SampleMask = UINT_MAX;
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.NumRenderTargets = 1;
		pso.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
		pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
		pso.SampleDesc.Count = 1;

		ComPtr<ID3D12PipelineState> created;
		if (FAILED(dev->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&created))))
		{
			m_lastError = "Create puppet PSO failed";
			return false;
		}
		// 作り直しの時は、前の PSO を GPU が使い終わってから手放す。
		if (m_pso)
		{
			struct Old { ComPtr<ID3D12PipelineState> pso; };
			auto old = std::make_shared<Old>();
			old->pso = std::move(m_pso);
			DeferRelease(std::move(old));
		}
		m_pso = std::move(created);
		return true;
	}

	bool Renderer::ReloadPipelines()
	{
		if (!m_rootSig) return true;
		return CreatePso();
	}

	bool Renderer::CreateTarget(uint32_t size)
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) { m_lastError = "Dx12Device is not ready"; return false; }

		static const FLOAT kTransparent[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		if (!m_color.Init(size, size, DXGI_FORMAT_R16G16B16A16_FLOAT, false, 1, 0, kTransparent))
		{
			m_lastError = "Create puppet color target failed";
			return false;
		}

		D3D12_DESCRIPTOR_HEAP_DESC srvHeap{};
		srvHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		srvHeap.NumDescriptors = 1;
		srvHeap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		if (FAILED(dev->CreateDescriptorHeap(&srvHeap, IID_PPV_ARGS(&m_srvHeap))))
		{
			m_lastError = "Create puppet SRV heap failed";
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

	bool Renderer::EnsureGeometryCapacity(size_t vertexCount, size_t indexCount)
	{
		if (vertexCount <= m_vertexCapacity && indexCount <= m_indexCapacity && m_vb && m_ib) return true;
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) return false;

		// 足りなくなった時だけ作り直す（多めに確保しておく）。前のものは GPU が使い終わってから手放す。
		struct Old { ComPtr<ID3D12Resource> vb, ib; };
		auto old = std::make_shared<Old>();
		old->vb = std::move(m_vb);
		old->ib = std::move(m_ib);
		if (old->vb || old->ib) DeferRelease(std::move(old));
		m_vbMapped = m_ibMapped = nullptr;

		m_vertexCapacity = (std::max)(vertexCount * 2, static_cast<size_t>(4096));
		m_indexCapacity = (std::max)(indexCount * 2, static_cast<size_t>(16384));
		const size_t frames = Dx12Device::GetFrameCount();
		if (!CreateUploadBuffer(dev, m_vertexCapacity * sizeof(GpuVertex) * frames, m_vb, m_vbMapped) ||
			!CreateUploadBuffer(dev, m_indexCapacity * sizeof(uint32_t) * frames, m_ib, m_ibMapped))
		{
			m_lastError = "Create puppet geometry buffers failed";
			m_vertexCapacity = m_indexCapacity = 0;
			return false;
		}
		return true;
	}

	bool Renderer::EnsureReady(uint32_t size)
	{
		size = std::clamp<uint32_t>(size, 64u, 4096u);
		if (m_ready && size == m_size) return true;
		Term();
		if (!CreatePipeline() || !CreateTarget(size))
		{
			Term();
			return false;
		}
		m_size = size;
		m_ready = true;
		m_hasImage = false;
		return true;
	}

	void Renderer::Term()
	{
		m_shaderReload.Reset();
		struct GpuObjects
		{
			ComPtr<ID3D12DescriptorHeap> srvHeap;
			ComPtr<ID3D12RootSignature> rootSig;
			ComPtr<ID3D12PipelineState> pso;
			ComPtr<ID3D12Resource> vb, ib;
		};
		auto objects = std::make_shared<GpuObjects>();
		objects->srvHeap = std::move(m_srvHeap);
		objects->rootSig = std::move(m_rootSig);
		objects->pso = std::move(m_pso);
		objects->vb = std::move(m_vb);
		objects->ib = std::move(m_ib);
		m_color.TermDeferred();
		m_vbMapped = m_ibMapped = nullptr;
		m_vertexCapacity = m_indexCapacity = 0;
		m_srvGpu = {};
		m_ready = false;
		m_hasImage = false;
		m_size = 0;
		DeferRelease(std::move(objects));
	}

	bool Renderer::Render(const Rig& rig, const Pose& pose, float centerX, float centerY, float viewSize)
	{
		if (!m_ready || !m_pso) return false;
		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return false;

		// Sprite2D パスの外から呼ばれた時は描かない。戻り先が分からないため。
		D3D12_CPU_DESCRIPTOR_HANDLE passRtv{};
		uint32_t passW = 0, passH = 0;
		if (!Sprite2DPassTarget::Get(passRtv, passW, passH)) return false;
		if (!EnsureGeometryCapacity(pose.vertices.size(), pose.indices.size())) return false;

		// 頂点はここでクリップ座標へ直して書き込む。
		const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
		const size_t vbOffset = static_cast<size_t>(frame) * m_vertexCapacity;
		const size_t ibOffset = static_cast<size_t>(frame) * m_indexCapacity;
		auto* verts = reinterpret_cast<GpuVertex*>(m_vbMapped) + vbOffset;
		const float inv = 2.0f / (std::max)(viewSize, 1.0f);
		for (size_t i = 0; i < pose.vertices.size(); ++i)
		{
			const Vertex& v = pose.vertices[i];
			verts[i] = GpuVertex{ (v.x - centerX) * inv, (v.y - centerY) * inv, v.u, v.v, v.alpha };
		}
		if (!pose.indices.empty())
			std::memcpy(reinterpret_cast<uint32_t*>(m_ibMapped) + ibOffset, pose.indices.data(), pose.indices.size() * sizeof(uint32_t));

		// ---- 描画先を切り替える ----
		m_color.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_color.GetRtv();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		D3D12_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(m_size), static_cast<float>(m_size), 0.0f, 1.0f };
		cmd->RSSetViewports(1, &vp);
		D3D12_RECT sc{ 0, 0, static_cast<LONG>(m_size), static_cast<LONG>(m_size) };
		cmd->RSSetScissorRects(1, &sc);
		const FLOAT clear[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		m_color.Clear(clear, cmd);

		if (!pose.items.empty())
		{
			Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
			cmd->SetGraphicsRootSignature(m_rootSig.Get());
			cmd->SetPipelineState(m_pso.Get());
			cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

			D3D12_VERTEX_BUFFER_VIEW vbv{};
			vbv.BufferLocation = m_vb->GetGPUVirtualAddress() + vbOffset * sizeof(GpuVertex);
			vbv.SizeInBytes = static_cast<UINT>(pose.vertices.size() * sizeof(GpuVertex));
			vbv.StrideInBytes = sizeof(GpuVertex);
			cmd->IASetVertexBuffers(0, 1, &vbv);
			D3D12_INDEX_BUFFER_VIEW ibv{};
			ibv.BufferLocation = m_ib->GetGPUVirtualAddress() + ibOffset * sizeof(uint32_t);
			ibv.SizeInBytes = static_cast<UINT>(pose.indices.size() * sizeof(uint32_t));
			ibv.Format = DXGI_FORMAT_R32_UINT;
			cmd->IASetIndexBuffer(&ibv);

			// 描く順に並んだパーツのうち、同じテクスチャ（アトラス）が続く所は1回の描画にまとめる。
			// インデックスは描く順に隙間なく並んでいるので、続きなら範囲をつなげるだけでよい。
			// 重なり順はインデックスの順のまま（1回の描画の中でも三角形は並んだ順に合成される）。
			D3D12_GPU_DESCRIPTOR_HANDLE batchSrv{};
			uint32_t batchFirst = 0, batchCount = 0;
			const auto flush = [&]()
				{
					if (batchCount == 0) return;
					cmd->SetGraphicsRootDescriptorTable(0, batchSrv);
					cmd->DrawIndexedInstanced(batchCount, 1, batchFirst, 0, 0);
					batchCount = 0;
				};
			for (const DrawItem& item : pose.items)
			{
				const auto& tex = rig.PartTexture(item.part);
				if (!tex || tex->GetSrvGpuHandle().ptr == 0 || item.indexCount == 0) continue;
				const D3D12_GPU_DESCRIPTOR_HANDLE srv = tex->GetSrvGpuHandle();
				if (batchCount > 0 && srv.ptr == batchSrv.ptr && item.firstIndex == batchFirst + batchCount)
				{
					batchCount += item.indexCount;
					continue;
				}
				flush();
				batchSrv = srv;
				batchFirst = item.firstIndex;
				batchCount = item.indexCount;
			}
			flush();
		}

		// ---- 元へ戻す ----
		m_color.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		Sprite2DPassTarget::Restore(cmd);
		m_hasImage = true;
		return true;
	}
}
