#include "Pch.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"
#include "Framework/Core/Logger.h"

using Microsoft::WRL::ComPtr;

namespace
{
	// 組み込みシェーダーのパス（プロジェクトルートからの相対）。
	constexpr const char* kDefaultFullscreenVSPath = "HotReloadSamplePlugin/Scr/Common/Shader/FullscreenShader2D/FullscreenTriangle_VS.hlsl";
	constexpr const char* kSpriteCompatibleVSPath = "HotReloadSamplePlugin/Scr/Common/Shader/FullscreenShader2D/SpriteCompatible_VS.hlsl";
	constexpr const char* kSpriteCompatiblePSPath = "HotReloadSamplePlugin/Scr/Common/Shader/FullscreenShader2D/SpriteCompatible_PS.hlsl";

	// カレントディレクトリと exe のフォルダ、およびそれぞれの親を順に探す。
	// EngineCore 側のシェーダー読み込みと同じ探し方。
	std::filesystem::path ResolveShaderFilePath(const std::filesystem::path& relative)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		if (relative.is_absolute()) return relative;

		std::vector<fs::path> starts;
		const fs::path cwd = fs::current_path(ec);
		if (!ec && !cwd.empty()) starts.push_back(cwd);

		wchar_t exePath[MAX_PATH]{};
		const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
		if (len > 0 && len < MAX_PATH) starts.push_back(fs::path(exePath).parent_path());

		constexpr int kMaxParentSearchDepth = 8;
		for (fs::path dir : starts)
		{
			for (int i = 0; i < kMaxParentSearchDepth && !dir.empty(); ++i)
			{
				const fs::path candidate = dir / relative;
				if (fs::is_regular_file(candidate, ec)) return candidate;
				const fs::path parent = dir.parent_path();
				if (parent == dir) break;
				dir = parent;
			}
		}
		return {};
	}

	UINT GetShaderCompileFlags()
	{
		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
		flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
		return flags;
	}

	bool ReadShaderSourceFile(const std::filesystem::path& path, std::string& outSource)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) return false;
		outSource.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
		// UTF-8 BOM は D3DCompile が読めないので外す。
		if (outSource.size() >= 3 &&
			static_cast<unsigned char>(outSource[0]) == 0xEF &&
			static_cast<unsigned char>(outSource[1]) == 0xBB &&
			static_cast<unsigned char>(outSource[2]) == 0xBF)
		{
			outSource.erase(0, 3);
		}
		return true;
	}

	struct SpriteCompatibleState
	{
		bool ready = false;
		std::string lastError;
		ComPtr<ID3D12RootSignature> rootSig;
		ComPtr<ID3D12PipelineState> pso;
	};

	static SpriteCompatibleState& GetSpriteCompatibleState()
	{
		static SpriteCompatibleState state;
		return state;
	}

	static D3D12_RENDER_TARGET_BLEND_DESC HRShader_MakeAlphaBlendRT()
	{
		D3D12_RENDER_TARGET_BLEND_DESC rt{};
		rt.BlendEnable = TRUE;
		rt.LogicOpEnable = FALSE;
		rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
		rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
		rt.BlendOp = D3D12_BLEND_OP_ADD;
		rt.SrcBlendAlpha = D3D12_BLEND_ONE;
		rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
		rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		rt.LogicOp = D3D12_LOGIC_OP_NOOP;
		rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		return rt;
	}

	static D3D12_DEPTH_STENCIL_DESC HRShader_MakeNoDepthStencil()
	{
		D3D12_DEPTH_STENCIL_DESC ds{};
		ds.DepthEnable = FALSE;
		ds.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		ds.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
		ds.StencilEnable = FALSE;
		ds.StencilReadMask = 0;
		ds.StencilWriteMask = 0;
		return ds;
	}

	static bool HRShader_CreateGraphicsPipelineStateLocal(
		ID3D12Device* device,
		ID3D12RootSignature* rootSignature,
		const D3D12_INPUT_ELEMENT_DESC* inputElements,
		UINT inputElementCount,
		DXGI_FORMAT rtvFormat,
		D3D12_CULL_MODE cullMode,
		ID3DBlob* vsBlob,
		ID3DBlob* psBlob,
		ComPtr<ID3D12PipelineState>& outPipelineState,
		std::string& outError)
	{
		outPipelineState.Reset();

		if (!device || !rootSignature || !vsBlob || !psBlob)
		{
			outError = "Create PSO failed: device/rootSignature/shader blob is null";
			return false;
		}

		D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
		pso.pRootSignature = rootSignature;
		pso.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
		pso.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
		pso.InputLayout = { inputElements, inputElementCount };

		pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		pso.RasterizerState.CullMode = cullMode;
		pso.RasterizerState.FrontCounterClockwise = FALSE;
		pso.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		pso.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		pso.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
		pso.RasterizerState.DepthClipEnable = TRUE;
		pso.RasterizerState.MultisampleEnable = FALSE;
		pso.RasterizerState.AntialiasedLineEnable = FALSE;
		pso.RasterizerState.ForcedSampleCount = 0;
		pso.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;

		pso.BlendState.AlphaToCoverageEnable = FALSE;
		pso.BlendState.IndependentBlendEnable = FALSE;
		pso.BlendState.RenderTarget[0] = HRShader_MakeAlphaBlendRT();

		pso.DepthStencilState = HRShader_MakeNoDepthStencil();
		pso.SampleMask = UINT_MAX;
		pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		pso.NumRenderTargets = 1;
		pso.RTVFormats[0] = rtvFormat;
		pso.DSVFormat = DXGI_FORMAT_UNKNOWN;
		pso.SampleDesc.Count = 1;
		pso.SampleDesc.Quality = 0;

		if (!CreateCachedGraphicsPipelineState(device, pso, outPipelineState))
		{
			outError = "CreateGraphicsPipelineState local failed.";
			Debug::Logger::Instance().Error("FullscreenShader2D", "%s", outError.c_str());
			return false;
		}

		return true;
	}

	static bool EnsureSpriteCompatibleState()
	{
		auto& state = GetSpriteCompatibleState();
		if (state.ready) return true;

		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev)
		{
			state.lastError = "Dx12Device is not ready";
			return false;
		}

		RootSignatureBuilder rs;
		rs.AddCBV(0, D3D12_SHADER_VISIBILITY_ALL)
			.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL)
			.AddStaticSampler(0,
				D3D12_FILTER_MIN_MAG_MIP_LINEAR,
				D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
				D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
				D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
				D3D12_SHADER_VISIBILITY_PIXEL);

		if (!rs.Build(dev, state.rootSig))
		{
			state.lastError = "Create sprite compatible root signature failed";
			return false;
		}

		ComPtr<ID3DBlob> vs;
		ComPtr<ID3DBlob> ps;
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("HotReloadSpriteCompatibleVS", kSpriteCompatibleVSPath, "main", "vs_5_0", vs, state.lastError))
		{
			return false;
		}
		if (!HRShader::FullscreenShader2D::CompileShaderFromFile("HotReloadSpriteCompatiblePS", kSpriteCompatiblePSPath, "main", "ps_5_0", ps, state.lastError))
		{
			return false;
		}

		D3D12_INPUT_ELEMENT_DESC layout[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
			  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12,
			  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		};

		if (!HRShader_CreateGraphicsPipelineStateLocal(
			dev,
			state.rootSig.Get(),
			layout,
			_countof(layout),
			DXGI_FORMAT_R16G16B16A16_FLOAT,
			D3D12_CULL_MODE_BACK,
			vs.Get(),
			ps.Get(),
			state.pso,
			state.lastError))
		{
			if (state.lastError.empty()) state.lastError = "Create sprite compatible PSO failed";
			return false;
		}

		state.ready = true;
		return true;
	}
}

namespace HRShader
{
	FullscreenShader2D::~FullscreenShader2D()
	{
		Term();
	}

	bool FullscreenShader2D::CompileShader(const char* name,
		const char* source,
		const char* entry,
		const char* target,
		ComPtr<ID3DBlob>& outBlob,
		std::string& outError)
	{
		outBlob.Reset();
		outError.clear();

		if (!source || !entry || !target)
		{
			outError = "shader source / entry / target is null";
			return false;
		}

		const UINT flags = GetShaderCompileFlags();

		ComPtr<ID3DBlob> err;
		const HRESULT hr = CachedD3DCompile(
			source,
			std::strlen(source),
			name ? name : "HotReloadShader",
			nullptr,
			D3D_COMPILE_STANDARD_FILE_INCLUDE,
			entry,
			target,
			flags,
			0,
			outBlob.GetAddressOf(),
			err.GetAddressOf());

		if (FAILED(hr))
		{
			if (err && err->GetBufferPointer())
			{
				outError.assign(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
			}
			else
			{
				std::ostringstream oss;
				oss << "D3DCompile failed. hr=0x" << std::hex << static_cast<unsigned>(hr);
				outError = oss.str();
			}
			Debug::Logger::Instance().Error("FullscreenShader2D", "%s", outError.c_str());
			return false;
		}
		return true;
	}

	void FullscreenShader2D::PrewarmAsync(const BuildDesc& desc)
	{
		const char* name = desc.name ? desc.name : "HotReloadShader";
		const UINT flags = GetShaderCompileFlags();
		const auto prewarmFile = [&](const char* relativePath, const char* entry, const char* target)
		{
			if (!relativePath || !*relativePath || !entry || !target) return;
			const std::filesystem::path resolved = ResolveShaderFilePath(std::filesystem::path(relativePath));
			std::string source;
			if (resolved.empty() || !ReadShaderSourceFile(resolved, source)) return;
			// CompileShader と同じ引数（名前・エントリ・ターゲット・フラグ）にしてキャッシュのキーを揃える。
			PrewarmShaderBytecodeAsync(std::move(source), name, entry, target, flags, 0u);
		};
		prewarmFile(desc.vertexShaderFile ? desc.vertexShaderFile : kDefaultFullscreenVSPath, desc.vertexEntry, desc.vertexTarget);
		prewarmFile(desc.pixelShaderFile, desc.pixelEntry, desc.pixelTarget);
	}

	void FullscreenShader2D::PrewarmKnownShadersAsync()
	{
		// 各シェーダークラスの EnsureReady / Init と同じ name と PS。ここがずれてもキャッシュに当たらないだけで、
		// 描く瞬間に従来どおりコンパイルされる（壊れはしない）。
		struct Entry { const char* name; const char* ps; };
		static constexpr Entry kEntries[] =
		{
			{ "HotReloadPersonaGhostFx",  "HotReloadSamplePlugin/Scr/Game/Shader/PersonaGhostFxShader/PersonaGhostFx_PS.hlsl" },
			{ "HotReloadPersonaBackdrop", "HotReloadSamplePlugin/Scr/Game/Shader/PersonaBackdropShader/PersonaBackdrop_PS.hlsl" },
			{ "HotReloadPersonaCutIn",    "HotReloadSamplePlugin/Scr/Game/Shader/PersonaCutInShader/PersonaCutIn_PS.hlsl" },
			{ "HotReloadGameFeelOverlay", "HotReloadSamplePlugin/Scr/Game/Shader/GameFeelOverlayShader/GameFeelOverlay_PS.hlsl" },
			{ "HotReloadStageCrystal",    "HotReloadSamplePlugin/Scr/Game/Shader/StageCrystalShader/StageCrystal_PS.hlsl" },
			{ "HotReloadSunBurnOverlay",  "HotReloadSamplePlugin/Scr/Game/Shader/SunBurnOverlayShader/SunBurnOverlay_PS.hlsl" },
			{ "HotReloadTimeWarpOverlay", "HotReloadSamplePlugin/Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlay_PS.hlsl" },
			{ "HotReloadTreeGrowthClock", "HotReloadSamplePlugin/Scr/Game/Shader/TreeGrowthClockShader/TreeGrowthClock_PS.hlsl" },
			{ "CurvedUiWarp",             "HotReloadSamplePlugin/Scr/Common/Shader/CurvedUiSurface/CurvedUiWarp_PS.hlsl" },
			{ "Puppet2DFrame",            "HotReloadSamplePlugin/Scr/Common/Puppet2D/Puppet2DFrame_PS.hlsl" },
		};
		for (const Entry& e : kEntries)
		{
			BuildDesc desc{};
			desc.name = e.name;
			desc.pixelShaderFile = e.ps;
			PrewarmAsync(desc);
		}
	}

	bool FullscreenShader2D::CompileShaderFromFile(const char* name,
		const char* relativePath,
		const char* entry,
		const char* target,
		ComPtr<ID3DBlob>& outBlob,
		std::string& outError)
	{
		outBlob.Reset();
		outError.clear();

		if (!relativePath || !*relativePath)
		{
			outError = "shader file path is null";
			return false;
		}

		const std::filesystem::path resolved = ResolveShaderFilePath(std::filesystem::path(relativePath)); // パスは ASCII 前提
		std::string source;
		if (resolved.empty() || !ReadShaderSourceFile(resolved, source))
		{
			outError = std::string("shader file not found: ") + relativePath;
			Debug::Logger::Instance().Error("FullscreenShader2D", "%s", outError.c_str());
			return false;
		}

		// 実行中にファイルが保存されたら作り直せるよう、EngineCore の ShaderHotReload にコンパイル条件を渡す。
		ShaderHotReload::Instance().RecordFileCompile(resolved, nullptr, entry, target, GetShaderCompileFlags(), 0);

		if (!CompileShader(name, source.c_str(), entry, target, outBlob, outError))
		{
			outError = std::string(relativePath) + "\n" + outError;
			return false;
		}
		return true;
	}

	bool FullscreenShader2D::Init(const BuildDesc& desc)
	{
		Term();

		m_desc = desc;
		// 名前はログと UI 用。desc.name は静的な文字列を渡す前提。
		m_shaderReload = ShaderHotReload::Instance().Register(desc.name ? desc.name : "HotReloadFullscreenShader2D", [this]() { return ReloadPipelines(); });
		m_name = desc.name ? desc.name : "HotReloadFullscreenShader2D";
		m_lastError.clear();

		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev)
		{
			m_lastError = "Dx12Device is not ready";
			return false;
		}

		m_useTexture = desc.useTexture;
		m_maxDrawsPerFrame = (std::max)(desc.maxDrawsPerFrame, 1u);
		m_extendedConstants = desc.extendedConstants;
		m_lastFrameIndex = UINT32_MAX;
		m_drawInFrame = 0;
		if (!CreateRootSignature()) return false;
		if (!CreatePipelineState(desc)) return false;

		const uint32_t frameCount = Dx12Device::GetFrameCount();
		const size_t cbCount = static_cast<size_t>(frameCount) * m_maxDrawsPerFrame;
		const bool cbOk = m_extendedConstants ? m_cbEx.Init(dev, cbCount) : m_cb.Init(dev, cbCount);
		if (!cbOk)
		{
			m_lastError = "Create constant buffer failed";
			return false;
		}

		m_ready = true;
		return true;
	}

	void FullscreenShader2D::Term()
	{
		m_shaderReload.Reset();
		// 定数バッファ・PSO・ルートシグネチャは、まだ GPU が実行中のフレームから参照されている。
		// その場で解放すると、シーン切り替え（リトライ等）でSystemごと破棄された直後に
		// GPU が解放済みのメモリを読み、デバイスがハングする（画面が固まる）。
		// Dx12Device の遅延解放へ渡し、GPU が使い終わってから解放する。
		struct GpuObjects
		{
			Microsoft::WRL::ComPtr<ID3D12Resource> cb;
			Microsoft::WRL::ComPtr<ID3D12Resource> cbEx;
			Microsoft::WRL::ComPtr<ID3D12PipelineState> pso;
			Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSig;
		};
		auto objects = std::make_shared<GpuObjects>();
		objects->cb = m_cb.DetachResource();
		objects->cbEx = m_cbEx.DetachResource();
		objects->pso = std::move(m_pso);
		objects->rootSig = std::move(m_rootSig);
		m_ready = false;

		const bool hasGpuObjects = objects->cb || objects->cbEx || objects->pso || objects->rootSig;
		if (!hasGpuObjects) return;
		try
		{
			auto& device = Dx12Device::Instance();
			if (device.GetDevice())
			{
				device.DeferSharedRelease(std::move(objects), Dx12Device::GetFrameCount() + 1);
			}
		}
		catch (...)
		{
			// 遅延解放へ渡せない時（終了処理中など）は、ここで解放される。
		}
	}

	bool FullscreenShader2D::CreateRootSignature()
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev)
		{
			m_lastError = "Dx12Device is not ready";
			return false;
		}

		RootSignatureBuilder rs;
		rs.AddCBV(0, D3D12_SHADER_VISIBILITY_ALL);
		if (m_useTexture)
		{
			// b0 の次に t0 のテーブルを置く。Draw側のルートパラメータ番号と揃える。
			rs.AddSRVTable(0, 1, D3D12_SHADER_VISIBILITY_PIXEL);
			// 画面外を読んだ時に反対側の色を拾わないよう、必ずClampにする。
			rs.AddStaticSampler(0,
				D3D12_FILTER_MIN_MAG_MIP_LINEAR,
				D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
				D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
				D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
				D3D12_SHADER_VISIBILITY_PIXEL);
		}
		if (!rs.Build(dev, m_rootSig))
		{
			m_lastError = "Create root signature failed";
			return false;
		}
		return true;
	}

	bool FullscreenShader2D::ReloadPipelines()
	{
		// 初期化に失敗している時は、使う側が毎回 Init し直すので何もしない。
		if (!m_ready || !m_rootSig) return true;
		if (!CreatePipelineState(m_desc))
		{
			m_ready = false; // 次の EnsureReady で Init からやり直させる
			return false;
		}
		return true;
	}

	bool FullscreenShader2D::CreatePipelineState(const BuildDesc& desc)
	{
		auto* dev = Dx12Device::Instance().GetDevice();
		if (!dev)
		{
			m_lastError = "Dx12Device is not ready";
			return false;
		}

		ComPtr<ID3DBlob> vs;
		ComPtr<ID3DBlob> ps;
		const char* vsFile = desc.vertexShaderFile ? desc.vertexShaderFile : kDefaultFullscreenVSPath;

		if (!CompileShaderFromFile(desc.name, vsFile, desc.vertexEntry, desc.vertexTarget, vs, m_lastError))
		{
			return false;
		}
		if (!CompileShaderFromFile(desc.name, desc.pixelShaderFile, desc.pixelEntry, desc.pixelTarget, ps, m_lastError))
		{
			return false;
		}

		if (!HRShader_CreateGraphicsPipelineStateLocal(
			dev,
			m_rootSig.Get(),
			nullptr,
			0,
			desc.rtvFormat,
			D3D12_CULL_MODE_NONE,
			vs.Get(),
			ps.Get(),
			m_pso,
			m_lastError))
		{
			if (m_lastError.empty()) m_lastError = "Create fullscreen PSO failed";
			return false;
		}

		return true;
	}

	size_t FullscreenShader2D::NextConstantSlot()
	{
		const uint32_t frameIndex = Dx12Device::Instance().GetFrameIndex();
		if (frameIndex != m_lastFrameIndex)
		{
			m_lastFrameIndex = frameIndex;
			m_drawInFrame = 0;
		}
		// 枠を超えたら折り返す（同じフレームで上限を超えて描いた分だけ値が混ざる）。
		const uint32_t slot = m_drawInFrame % m_maxDrawsPerFrame;
		++m_drawInFrame;
		return ConstantBuffer<DrawConstants>::CalcFrameElementIndex(frameIndex, m_maxDrawsPerFrame, slot);
	}

	D3D12_GPU_VIRTUAL_ADDRESS FullscreenShader2D::WriteConstants(const DrawConstants& constants)
	{
		if (m_extendedConstants)
		{
			DrawConstantsEx ex{};
			ex.base = constants;
			return WriteConstants(ex);
		}
		const size_t index = NextConstantSlot();
		m_cb.Update(constants, index);
		return m_cb.GetGpuAddress(index);
	}

	D3D12_GPU_VIRTUAL_ADDRESS FullscreenShader2D::WriteConstants(const DrawConstantsEx& constants)
	{
		if (!m_extendedConstants) return WriteConstants(constants.base);
		const size_t index = NextConstantSlot();
		m_cbEx.Update(constants, index);
		return m_cbEx.GetGpuAddress(index);
	}

	void FullscreenShader2D::Draw(const DrawConstants& constants)
	{
		if (!m_ready) return;

		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return;

		const D3D12_GPU_VIRTUAL_ADDRESS cbAddress = WriteConstants(constants);

		cmd->SetGraphicsRootSignature(m_rootSig.Get());
		cmd->SetPipelineState(m_pso.Get());
		cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		cmd->IASetVertexBuffers(0, 0, nullptr);
		cmd->SetGraphicsRootConstantBufferView(0, cbAddress);
		cmd->DrawInstanced(3, 1, 0, 0);
	}

	void FullscreenShader2D::DrawWithTexture(const DrawConstants& constants,
		ID3D12DescriptorHeap* srvHeap,
		D3D12_GPU_DESCRIPTOR_HANDLE srv)
	{
		if (!m_ready || !m_useTexture || !srvHeap || srv.ptr == 0) return;
		IssueTextureDraw(WriteConstants(constants), srvHeap, srv);
	}

	void FullscreenShader2D::DrawWithTexture(const DrawConstantsEx& constants,
		ID3D12DescriptorHeap* srvHeap,
		D3D12_GPU_DESCRIPTOR_HANDLE srv)
	{
		if (!m_ready || !m_useTexture || !srvHeap || srv.ptr == 0) return;
		IssueTextureDraw(WriteConstants(constants), srvHeap, srv);
	}

	void FullscreenShader2D::IssueTextureDraw(D3D12_GPU_VIRTUAL_ADDRESS cbAddress,
		ID3D12DescriptorHeap* srvHeap,
		D3D12_GPU_DESCRIPTOR_HANDLE srv)
	{
		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return;

		// 他が使っていたヒープを踏まないよう、Dx12Device側のキャッシュ経由で差し替える。
		Dx12Device::Instance().BindCbvSrvUavHeap(cmd, srvHeap);

		cmd->SetGraphicsRootSignature(m_rootSig.Get());
		cmd->SetPipelineState(m_pso.Get());
		cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		cmd->IASetVertexBuffers(0, 0, nullptr);
		cmd->SetGraphicsRootConstantBufferView(0, cbAddress);
		cmd->SetGraphicsRootDescriptorTable(1, srv);
		cmd->DrawInstanced(3, 1, 0, 0);
	}

	void FullscreenShader2D::RestoreSpriteCompatibleState()
	{
		if (!EnsureSpriteCompatibleState()) return;

		auto* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return;

		auto& state = GetSpriteCompatibleState();
		cmd->SetGraphicsRootSignature(state.rootSig.Get());
		cmd->SetPipelineState(state.pso.Get());
		cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
	}
}
