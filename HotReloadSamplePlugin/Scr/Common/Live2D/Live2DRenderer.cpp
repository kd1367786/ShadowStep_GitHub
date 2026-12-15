#include "Pch.h"
#include "Scr/Common/Live2D/Live2DRenderer.h"

#include <CubismFramework.hpp>
#include <Model/CubismModel.hpp>
#include <Model/CubismModelMultiplyAndScreenColor.hpp>
#include <Math/CubismModelMatrix.hpp>
#include <Rendering/csmBlendMode.hpp>

#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Device/Sprite2DPassTarget.h"
#include "Scr/Common/Live2D/Live2DModel.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr const char* kLive2DShaderPath = "HotReloadSamplePlugin/Scr/Common/Live2D/Live2D.hlsl";
	constexpr size_t kMaxMasks = 32;   // 1フレームに使うマスクの組み合わせの上限（超えた分はマスク無しで描く）

	// シェーダーへ渡す 1 描画ぶんの値（ルート定数）
	struct DrawConstants
	{
		float base[4];      // rgb: モデル色、a: 不透明度
		float multiply[4];  // 乗算色
		float screen[4];    // スクリーン色
		float params[4];    // x: マスク（0 無し / 1 通常 / 2 反転）
	};
	static_assert(sizeof(DrawConstants) == 64, "DrawConstants must be 16 floats");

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

	D3D12_RENDER_TARGET_BLEND_DESC MakeBlend(D3D12_BLEND src, D3D12_BLEND dst, D3D12_BLEND srcA, D3D12_BLEND dstA, D3D12_BLEND_OP op = D3D12_BLEND_OP_ADD)
	{
		D3D12_RENDER_TARGET_BLEND_DESC rt{};
		rt.BlendEnable = TRUE;
		rt.SrcBlend = src;
		rt.DestBlend = dst;
		rt.BlendOp = op;
		rt.SrcBlendAlpha = srcA;
		rt.DestBlendAlpha = dstA;
		rt.BlendOpAlpha = op;
		rt.LogicOp = D3D12_LOGIC_OP_NOOP;
		rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		return rt;
	}
}

namespace HRLive2D
{
	Renderer::~Renderer()
	{
		Term();
	}

	ID3D12DescriptorHeap* Renderer::GetSrvHeap() const
	{
		return gSrvAllocator.GetHeap();
	}

	bool Renderer::CreatePipeline()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) { m_lastError = "Dx12Device is not ready"; return false; }

		RootSignatureBuilder rs;
		rs.Add32BitConstants(0, sizeof(DrawConstants) / 4, D3D12_SHADER_VISIBILITY_PIXEL);
		rs.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL); // t0: モデルのテクスチャ
		rs.AddSRVTable(1, 1, D3D12_SHADER_VISIBILITY_PIXEL); // t1: マスク
		rs.AddStaticSampler(0,
			D3D12_FILTER_MIN_MAG_MIP_LINEAR,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
			D3D12_SHADER_VISIBILITY_PIXEL);
		if (!rs.Build(dev, m_rootSig)) { m_lastError = "Create Live2D root signature failed"; return false; }

		if (!CreatePsos()) return false;
		m_shaderReload = ShaderHotReload::Instance().Register("Live2D", [this]() { return ReloadPipelines(); });
		return true;
	}

	bool Renderer::CreatePsos()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev || !m_rootSig) { m_lastError = "Dx12Device / root signature is not ready"; return false; }

		ComPtr<ID3DBlob> vs, ps, psMask;
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("Live2D", kLive2DShaderPath, "VSMain", "vs_5_0", vs, m_lastError)) return false;
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("Live2D", kLive2DShaderPath, "PSMain", "ps_5_0", ps, m_lastError)) return false;
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("Live2D", kLive2DShaderPath, "PSMask", "ps_5_0", psMask, m_lastError)) return false;

		static const D3D12_INPUT_ELEMENT_DESC layout[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		};
		static_assert(sizeof(GpuVertex) == 16, "Live2D input layout must match GpuVertex");

		D3D12_GRAPHICS_PIPELINE_STATE_DESC base{};
		base.pRootSignature = m_rootSig.Get();
		base.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
		base.InputLayout = { layout, _countof(layout) };
		base.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		base.RasterizerState.FrontCounterClockwise = FALSE;
		base.RasterizerState.DepthClipEnable = TRUE;
		base.DepthStencilState.DepthEnable = FALSE;
		base.DepthStencilState.StencilEnable = FALSE;
		base.SampleMask = UINT_MAX;
		base.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		base.NumRenderTargets = 1;
		base.SampleDesc.Count = 1;

		// 公式の D3D11 描画（CubismRenderState_D3D11）と同じ合成
		const D3D12_RENDER_TARGET_BLEND_DESC blends[Blend_Count] =
		{
			MakeBlend(D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA),   // 通常
			MakeBlend(D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_ONE),                      // 加算
			MakeBlend(D3D12_BLEND_DEST_COLOR, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_ZERO, D3D12_BLEND_ONE),     // 乗算
		};

		ComPtr<ID3D12PipelineState> created[Blend_Count][2];
		for (int b = 0; b < Blend_Count; ++b)
		{
			for (int cull = 0; cull < 2; ++cull)
			{
				D3D12_GRAPHICS_PIPELINE_STATE_DESC d = base;
				d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
				// 公式は反時計回りの面を消す（Cull_Ccw）。時計回りを表にして裏（反時計回り）を消す。
				d.RasterizerState.CullMode = cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
				d.BlendState.RenderTarget[0] = blends[b];
				d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
				if (FAILED(dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&created[b][cull]))))
				{
					m_lastError = "Create Live2D PSO failed";
					return false;
				}
			}
		}

		// マスク: 重なったマスクのうち一番濃い所を残す
		ComPtr<ID3D12PipelineState> mask;
		{
			D3D12_GRAPHICS_PIPELINE_STATE_DESC d = base;
			d.PS = { psMask->GetBufferPointer(), psMask->GetBufferSize() };
			d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
			d.BlendState.RenderTarget[0] = MakeBlend(D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_OP_MAX);
			d.RTVFormats[0] = DXGI_FORMAT_R8_UNORM;
			if (FAILED(dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&mask))))
			{
				m_lastError = "Create Live2D mask PSO failed";
				return false;
			}
		}

		// 作り直しの時は、前の PSO を GPU が使い終わってから手放す。
		struct Old { ComPtr<ID3D12PipelineState> psos[Blend_Count * 2 + 1]; };
		auto old = std::make_shared<Old>();
		int n = 0;
		for (int b = 0; b < Blend_Count; ++b)
			for (int cull = 0; cull < 2; ++cull)
			{
				old->psos[n++] = std::move(m_pso[b][cull]);
				m_pso[b][cull] = std::move(created[b][cull]);
			}
		old->psos[n] = std::move(m_maskPso);
		m_maskPso = std::move(mask);
		DeferRelease(std::move(old));
		return true;
	}

	bool Renderer::ReloadPipelines()
	{
		if (!m_rootSig) return true;
		return CreatePsos();
	}

	bool Renderer::CreateTargets(uint32_t size)
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) { m_lastError = "Dx12Device is not ready"; return false; }
		static const FLOAT kTransparent[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		if (!m_color.Init(size, size, DXGI_FORMAT_R16G16B16A16_FLOAT, false, 1, 0, kTransparent) ||
			!m_colorSrv.CreateFromRenderTarget(dev, m_color.GetResource(), DXGI_FORMAT_R16G16B16A16_FLOAT))
		{
			m_lastError = "Create Live2D color target failed";
			return false;
		}
		return true;
	}

	Renderer::MaskTarget* Renderer::AcquireMask(size_t slot)
	{
		while (m_masks.size() <= slot)
		{
			auto mask = std::make_unique<MaskTarget>();
			static const FLOAT kZero[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
			auto* dev = Dx12Device::Instance().GetDevice();
			if (!dev || !mask->rt.Init(m_size, m_size, DXGI_FORMAT_R8_UNORM, false, 1, 0, kZero) ||
				!mask->srv.CreateFromRenderTarget(dev, mask->rt.GetResource(), DXGI_FORMAT_R8_UNORM))
				return nullptr;
			m_masks.push_back(std::move(mask));
		}
		return m_masks[slot].get();
	}

	bool Renderer::EnsureGeometryCapacity(size_t vertexCount, size_t indexCount)
	{
		if (vertexCount <= m_vertexCapacity && indexCount <= m_indexCapacity && m_vb && m_ib) return true;
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev) return false;

		struct Old { ComPtr<ID3D12Resource> vb, ib; };
		auto old = std::make_shared<Old>();
		old->vb = std::move(m_vb);
		old->ib = std::move(m_ib);
		if (old->vb || old->ib) DeferRelease(std::move(old));
		m_vbMapped = m_ibMapped = nullptr;

		m_vertexCapacity = (std::max)(vertexCount + vertexCount / 2, static_cast<size_t>(8192));
		m_indexCapacity = (std::max)(indexCount + indexCount / 2, static_cast<size_t>(32768));
		const size_t frames = Dx12Device::GetFrameCount();
		if (!CreateUploadBuffer(dev, m_vertexCapacity * sizeof(GpuVertex) * frames, m_vb, m_vbMapped) ||
			!CreateUploadBuffer(dev, m_indexCapacity * sizeof(uint16_t) * frames, m_ib, m_ibMapped))
		{
			m_lastError = "Create Live2D geometry buffers failed";
			m_vertexCapacity = m_indexCapacity = 0;
			return false;
		}
		return true;
	}

	bool Renderer::EnsureReady(uint32_t size)
	{
		size = std::clamp<uint32_t>(size, 128u, 4096u);
		if (m_ready && size == m_size) return true;
		Term();
		m_size = size;
		if (!CreatePipeline() || !CreateTargets(size))
		{
			Term();
			return false;
		}
		m_ready = true;
		m_hasImage = false;
		return true;
	}

	void Renderer::Term()
	{
		m_shaderReload.Reset();
		struct GpuObjects
		{
			ComPtr<ID3D12RootSignature> rootSig;
			ComPtr<ID3D12PipelineState> psos[Blend_Count * 2 + 1];
			ComPtr<ID3D12Resource> vb, ib;
		};
		auto objects = std::make_shared<GpuObjects>();
		objects->rootSig = std::move(m_rootSig);
		int n = 0;
		for (int b = 0; b < Blend_Count; ++b)
			for (int cull = 0; cull < 2; ++cull) objects->psos[n++] = std::move(m_pso[b][cull]);
		objects->psos[n] = std::move(m_maskPso);
		objects->vb = std::move(m_vb);
		objects->ib = std::move(m_ib);
		m_colorSrv.Term();
		m_color.TermDeferred();
		for (auto& mask : m_masks)
		{
			mask->srv.Term();
			mask->rt.TermDeferred();
		}
		m_masks.clear();
		m_vbMapped = m_ibMapped = nullptr;
		m_vertexCapacity = m_indexCapacity = 0;
		m_ready = false;
		m_hasImage = false;
		m_size = 0;
		DeferRelease(std::move(objects));
	}

	bool Renderer::Render(Model& model, float centerX, float centerY, float viewSize)
	{
		if (!m_ready || !m_maskPso) return false;
		Csm::CubismModel* core = model.CoreModel();
		Csm::CubismModelMatrix* matrix = model.ModelMatrix();
		if (!core || !matrix) return false;
		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return false;

		// Sprite2D パスの外から呼ばれた時は描かない。戻り先が分からないため。
		D3D12_CPU_DESCRIPTOR_HANDLE passRtv{};
		uint32_t passW = 0, passH = 0;
		if (!Sprite2DPassTarget::Get(passRtv, passW, passH)) return false;

		const int drawableCount = core->GetDrawableCount();
		if (drawableCount <= 0) return false;

		// ---- 描く順（描画順はオフスクリーンも含めた並び。オフスクリーンは飛ばす） ----
		const int offscreenCount = core->GetOffscreenCount();
		const int totalCount = drawableCount + offscreenCount;
		const Csm::csmInt32* renderOrders = core->GetRenderOrders();
		m_sorted.assign(static_cast<size_t>(totalCount), -1);
		for (int i = 0; i < drawableCount; ++i)
		{
			const int order = renderOrders[i];
			if (order >= 0 && order < totalCount) m_sorted[static_cast<size_t>(order)] = i;
		}
		if ((offscreenCount > 0 || core->IsBlendModeEnabled()) && !m_warnedBlend)
		{
			m_warnedBlend = true;
			Debug::Logger::Instance().Warn("Live2D", "This model uses Cubism 5.3 blend modes / offscreens; they are drawn as normal blending.");
		}

		// ---- 頂点・インデックスを詰める（モデル座標 → クリップ座標） ----
		size_t vertexTotal = 0, indexTotal = 0;
		for (int i = 0; i < drawableCount; ++i)
		{
			vertexTotal += static_cast<size_t>(core->GetDrawableVertexCount(i));
			indexTotal += static_cast<size_t>(core->GetDrawableVertexIndexCount(i));
		}
		if (!EnsureGeometryCapacity(vertexTotal, indexTotal)) return false;

		const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
		const size_t vbOffset = static_cast<size_t>(frame) * m_vertexCapacity;
		const size_t ibOffset = static_cast<size_t>(frame) * m_indexCapacity;
		auto* verts = reinterpret_cast<GpuVertex*>(m_vbMapped) + vbOffset;
		auto* inds = reinterpret_cast<uint16_t*>(m_ibMapped) + ibOffset;
		const float inv = 2.0f / (std::max)(viewSize, 1.0e-4f);
		m_baseVertex.resize(static_cast<size_t>(drawableCount));
		m_firstIndex.resize(static_cast<size_t>(drawableCount));
		uint32_t vCursor = 0, iCursor = 0;
		for (int i = 0; i < drawableCount; ++i)
		{
			const int vc = core->GetDrawableVertexCount(i);
			const int ic = core->GetDrawableVertexIndexCount(i);
			const Live2D::Cubism::Core::csmVector2* pos = core->GetDrawableVertexPositions(i);
			const Live2D::Cubism::Core::csmVector2* uv = core->GetDrawableVertexUvs(i);
			m_baseVertex[static_cast<size_t>(i)] = vCursor;
			m_firstIndex[static_cast<size_t>(i)] = iCursor;
			for (int v = 0; v < vc; ++v)
			{
				const float x = matrix->TransformX(pos[v].X);
				const float y = matrix->TransformY(pos[v].Y);
				// Live2D の UV は下が 0（公式シェーダーも 1 - v で読む）
				verts[vCursor + static_cast<uint32_t>(v)] = GpuVertex{ (x - centerX) * inv, (y - centerY) * inv, uv[v].X, 1.0f - uv[v].Y };
			}
			if (ic > 0) std::memcpy(inds + iCursor, core->GetDrawableVertexIndices(i), static_cast<size_t>(ic) * sizeof(uint16_t));
			vCursor += static_cast<uint32_t>(vc);
			iCursor += static_cast<uint32_t>(ic);
		}

		// ---- 描くものと、使うマスクの組み合わせを決める ----
		const Csm::csmInt32** masks = core->GetDrawableMasks();
		const Csm::csmInt32* maskCounts = core->GetDrawableMaskCounts();
		m_maskKeys.clear();
		m_maskSlotOf.assign(static_cast<size_t>(drawableCount), -1);
		std::vector<int> key;
		for (int i = 0; i < drawableCount; ++i)
		{
			if (maskCounts[i] <= 0) continue;
			if (!core->GetDrawableDynamicFlagIsVisible(i) || core->GetDrawableOpacity(i) <= 0.0f) continue;
			key.assign(masks[i], masks[i] + maskCounts[i]);
			auto it = m_maskKeys.find(key);
			if (it == m_maskKeys.end())
			{
				if (m_maskKeys.size() >= kMaxMasks) continue;
				it = m_maskKeys.emplace(key, static_cast<int>(m_maskKeys.size())).first;
			}
			m_maskSlotOf[static_cast<size_t>(i)] = it->second;
		}

		D3D12_VERTEX_BUFFER_VIEW vbv{};
		vbv.BufferLocation = m_vb->GetGPUVirtualAddress() + vbOffset * sizeof(GpuVertex);
		vbv.SizeInBytes = static_cast<UINT>((std::max<size_t>)(vertexTotal, 1) * sizeof(GpuVertex));
		vbv.StrideInBytes = sizeof(GpuVertex);
		D3D12_INDEX_BUFFER_VIEW ibv{};
		ibv.BufferLocation = m_ib->GetGPUVirtualAddress() + ibOffset * sizeof(uint16_t);
		ibv.SizeInBytes = static_cast<UINT>((std::max<size_t>)(indexTotal, 1) * sizeof(uint16_t));
		ibv.Format = DXGI_FORMAT_R16_UINT;

		Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
		cmd->SetGraphicsRootSignature(m_rootSig.Get());
		cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		cmd->IASetVertexBuffers(0, 1, &vbv);
		cmd->IASetIndexBuffer(&ibv);
		D3D12_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(m_size), static_cast<float>(m_size), 0.0f, 1.0f };
		D3D12_RECT sc{ 0, 0, static_cast<LONG>(m_size), static_cast<LONG>(m_size) };

		const auto drawMesh = [&](int i)
			{
				const int ic = core->GetDrawableVertexIndexCount(i);
				if (ic <= 0) return false;
				const auto& tex = model.TextureAt(core->GetDrawableTextureIndex(i));
				if (!tex || tex->GetSrvGpuHandle().ptr == 0) return false;
				cmd->SetGraphicsRootDescriptorTable(1, tex->GetSrvGpuHandle());
				cmd->DrawIndexedInstanced(static_cast<UINT>(ic), 1, m_firstIndex[static_cast<size_t>(i)],
					static_cast<INT>(m_baseVertex[static_cast<size_t>(i)]), 0);
				return true;
			};

		// ---- マスクを描く ----
		std::vector<MaskTarget*> maskTargets(m_maskKeys.size(), nullptr);
		for (const auto& [maskList, slot] : m_maskKeys)
		{
			MaskTarget* target = AcquireMask(static_cast<size_t>(slot));
			if (!target) continue;
			maskTargets[static_cast<size_t>(slot)] = target;
			target->rt.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
			const D3D12_CPU_DESCRIPTOR_HANDLE rtv = target->rt.GetRtv();
			cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
			cmd->RSSetViewports(1, &vp);
			cmd->RSSetScissorRects(1, &sc);
			const FLOAT zero[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
			target->rt.Clear(zero, cmd);
			cmd->SetPipelineState(m_maskPso.Get());
			for (int maskIndex : maskList)
			{
				if (maskIndex < 0 || maskIndex >= drawableCount) continue;
				drawMesh(maskIndex);
			}
			target->rt.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		}

		// ---- 本番 ----
		m_color.Transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
		const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_color.GetRtv();
		cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
		cmd->RSSetViewports(1, &vp);
		cmd->RSSetScissorRects(1, &sc);
		const FLOAT clear[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
		m_color.Clear(clear, cmd);

		const Csm::CubismModelMultiplyAndScreenColor& colors = core->GetOverrideMultiplyAndScreenColor();
		ID3D12PipelineState* currentPso = nullptr;
		for (int i : m_sorted)
		{
			if (i < 0) continue;
			if (!core->GetDrawableDynamicFlagIsVisible(i)) continue;
			const float opacity = core->GetDrawableOpacity(i);
			if (opacity <= 0.0f) continue;

			const Csm::csmBlendMode blend = core->GetDrawableBlendModeType(i);
			BlendKind kind = Blend_Normal;
			if (blend.GetColorBlendType() == Live2D::Cubism::Core::csmColorBlendType_AddCompatible) kind = Blend_Add;
			else if (blend.GetColorBlendType() == Live2D::Cubism::Core::csmColorBlendType_MultiplyCompatible) kind = Blend_Mult;
			const int cull = core->GetDrawableCulling(i) != 0 ? 1 : 0;
			ID3D12PipelineState* pso = m_pso[kind][cull].Get();
			if (pso != currentPso) { cmd->SetPipelineState(pso); currentPso = pso; }

			DrawConstants dc{};
			dc.base[0] = dc.base[1] = dc.base[2] = 1.0f;
			dc.base[3] = opacity;
			const auto mul = colors.GetDrawableMultiplyColor(i);
			const auto scr = colors.GetDrawableScreenColor(i);
			dc.multiply[0] = mul.R; dc.multiply[1] = mul.G; dc.multiply[2] = mul.B; dc.multiply[3] = mul.A;
			dc.screen[0] = scr.R; dc.screen[1] = scr.G; dc.screen[2] = scr.B; dc.screen[3] = scr.A;

			const int slot = m_maskSlotOf[static_cast<size_t>(i)];
			MaskTarget* maskTarget = slot >= 0 ? maskTargets[static_cast<size_t>(slot)] : nullptr;
			if (maskTarget)
			{
				dc.params[0] = core->GetDrawableInvertedMask(i) ? 2.0f : 1.0f;
				cmd->SetGraphicsRootDescriptorTable(2, maskTarget->srv.GetSrvGpuHandle());
			}
			else
			{
				// マスク無しでも t1 は何か差しておく（同じテクスチャで構わない。読まない）
				const auto& tex = model.TextureAt(core->GetDrawableTextureIndex(i));
				if (tex) cmd->SetGraphicsRootDescriptorTable(2, tex->GetSrvGpuHandle());
			}
			cmd->SetGraphicsRoot32BitConstants(0, sizeof(DrawConstants) / 4, &dc, 0);
			drawMesh(i);
		}

		// ---- 元へ戻す ----
		m_color.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		Sprite2DPassTarget::Restore(cmd);
		m_hasImage = true;
		return true;
	}
}
