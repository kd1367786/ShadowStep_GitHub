#include "EffekseerManagerDX12.h"

#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Asset/AssetMeta.h"

namespace
{
	// このプロジェクトでは通常深度を使う（Reversed-Z ではない）。
	constexpr bool kReversedDepth = false;
	constexpr float kEffekseerBaseFps = 60.0f;
	constexpr size_t kDefaultEffectCacheReserve = 64;

	static bool HasDirSep(const std::string& p)
	{
		return p.find('/') != std::string::npos || p.find('\\') != std::string::npos;
	}

	static bool IsAbsolutePath(const std::string& p)
	{
		if (p.size() >= 2)
		{
			// Windows のドライブ絶対パス（例: C:\...）。
			if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') return true;
			// UNC パス（例: \\server\share）。
			if (p[0] == '\\' && p[1] == '\\') return true;
			// POSIX 形式の絶対パス。Windows では稀だが絶対パスとして扱う。
			if (p[0] == '/') return true;
		}
		// Windows のルート相対パス（例: \...）。
		if (!p.empty() && p[0] == '\\') return true;
		return false;
	}

	// ディスク読み込み用のパスを解決する。
	// - 推奨: Asset/Effect/foo.efkefc のようなプロジェクト相対パス。
	// - 互換: ファイル名だけの場合は Asset/Effect → Asset/Data/Effect の順で探す。
	// - 日本語パスを含む環境でも壊れにくいよう Win32PathUtils でUTF-8解決する。
	static std::string ResolveEffectPath(const std::string& fileName)
	{
		if (fileName.empty()) return {};

		if (IsAbsolutePath(fileName))
		{
			return Win32PathUtils::NormalizeSlashes(fileName);
		}

		if (HasDirSep(fileName))
		{
			const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(fileName.c_str());
			if (!resolved.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolved.c_str()))
			{
				return Win32PathUtils::NormalizeSlashes(resolved);
			}
			return Win32PathUtils::NormalizeSlashes(fileName);
		}

		if (Win32PathUtils::FileExistsUtf8NoThrow(fileName.c_str()))
		{
			return fileName;
		}

		const std::string assetEffectPath = std::string("Asset/Effect/") + fileName;
		const std::string resolvedAssetEffect = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(assetEffectPath.c_str());
		if (!resolvedAssetEffect.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolvedAssetEffect.c_str()))
		{
			return Win32PathUtils::NormalizeSlashes(resolvedAssetEffect);
		}

		const std::string fallback = std::string(EffekseerPath) + fileName;
		const std::string resolvedFallback = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(fallback.c_str());
		if (!resolvedFallback.empty() && Win32PathUtils::FileExistsUtf8NoThrow(resolvedFallback.c_str()))
		{
			return Win32PathUtils::NormalizeSlashes(resolvedFallback);
		}

		return assetEffectPath;
	}
}

bool EffekseerManagerDX12::Init(int width, int height,
	DXGI_FORMAT renderTargetFormat,
	DXGI_FORMAT depthStencilFormat,
	int maxInstances)
{
	if (m_initialized) return true;

	m_width = width;
	m_height = height;

	auto& dev = Dx12Device::Instance();
	ID3D12Device* device = dev.GetDevice();
	ID3D12CommandQueue* queue = dev.GetCommandQueue();

	if (!device || !queue)
	{
		return false;
	}

	// 1) DX12 用レンダラーを作成する。
	// 実際にエンジンが描画しているフォーマットを渡す。
	DXGI_FORMAT rtFormats[1] = { renderTargetFormat };
	DXGI_FORMAT depthFormat = depthStencilFormat;

	m_renderer = EffekseerRendererDX12::Create(
		device,
		queue,
		static_cast<int32_t>(Dx12Device::GetFrameCount()),
		rtFormats,
		1,
		depthFormat,
		kReversedDepth,
		maxInstances);

	if (m_renderer == nullptr)
	{
		return false;
	}

	// 2) Effekseer のマネージャを作成する。
	m_manager = Effekseer::Manager::Create(maxInstances);
	if (m_manager == nullptr)
	{
		m_renderer.Reset();
		return false;
	}

	// 座標系を左手系に合わせる。
	m_manager->SetCoordinateSystem(Effekseer::CoordinateSystem::LH);

	// 3) レンダラ各モジュールをマネージャへ登録する。
	m_manager->SetSpriteRenderer(m_renderer->CreateSpriteRenderer());
	m_manager->SetRibbonRenderer(m_renderer->CreateRibbonRenderer());
	m_manager->SetRingRenderer(m_renderer->CreateRingRenderer());
	m_manager->SetTrackRenderer(m_renderer->CreateTrackRenderer());
	m_manager->SetModelRenderer(m_renderer->CreateModelRenderer());

	m_manager->SetTextureLoader(m_renderer->CreateTextureLoader());
	m_manager->SetModelLoader(m_renderer->CreateModelLoader());
	m_manager->SetMaterialLoader(m_renderer->CreateMaterialLoader());
	m_manager->SetCurveLoader(Effekseer::MakeRefPtr<Effekseer::CurveLoader>());

	// 4) DX12 コマンド補助（単一フレーム用メモリプール + コマンドリストラッパー）を作成する。
	auto graphicsDevice = m_renderer->GetGraphicsDevice();
	m_memoryPool = EffekseerRenderer::CreateSingleFrameMemoryPool(graphicsDevice);
	m_commandList = EffekseerRenderer::CreateCommandList(graphicsDevice, m_memoryPool);

	if (m_memoryPool == nullptr || m_commandList == nullptr)
	{
		Term();
		return false;
	}

	// エフェクト追加時の rehash を抑えるため、初期容量を少し確保しておく。
	m_effectCache.reserve(kDefaultEffectCacheReserve);
	m_effectShaderSettings.reserve(kDefaultEffectCacheReserve);
	m_effectShaderDrawOrder.reserve(kDefaultEffectCacheReserve);

	// Shader Mode付きEffekseer用の透明RTと合成PS。
	// 失敗してもEffekseer自体は無効化せず、DrawHandleを通常RTへ直接描画するフォールバックを使う。
	m_effectCompositeReady =
		m_effectShaderRT.Init(static_cast<UINT>(m_width), static_cast<UINT>(m_height), renderTargetFormat) &&
		m_effectShaderTexture.CreateFromRenderTarget(device, m_effectShaderRT.GetResource(), renderTargetFormat) &&
		m_effectCompositeShader.Init(device, renderTargetFormat);
	if (!m_effectCompositeReady)
	{
		m_effectCompositeShader.Term();
		m_effectShaderTexture.Term();
		m_effectShaderRT.Term();
	}

	// カメラ行列は描画直前に設定し、不要な更新と古い行列の使用を避ける。

	m_initialized = true;
	return true;
}

void EffekseerManagerDX12::Term()
{
	if (m_initialized)
	{
		StopAll();
	}

	m_effectShaderSettings.clear();
	m_effectShaderDrawOrder.clear();
	m_effectCompositeShader.Term();
	m_effectShaderTexture.Term();
	m_effectShaderRT.Term();
	m_effectCompositeReady = false;
	m_effectCache.clear();

	m_commandList.Reset();
	m_memoryPool.Reset();

	m_renderer.Reset();
	m_manager.Reset();
	m_width = 0;
	m_height = 0;
	m_initialized = false;
}

void EffekseerManagerDX12::Update(float deltaSeconds)
{
	if (!m_initialized || m_manager == nullptr) return;

	// Effekseer は「60fps 換算のフレーム数」を更新単位にする。
	float deltaFrame = deltaSeconds * kEffekseerBaseFps;
	if (deltaFrame < 0.0f) deltaFrame = 0.0f;

	m_manager->Update(deltaFrame);
	CleanupShaderEffectHandles();
}

void EffekseerManagerDX12::Draw(ID3D12GraphicsCommandList* cmd)
{
	D3D12_CPU_DESCRIPTOR_HANDLE nullHandle{};
	Draw(cmd, nullHandle, nullHandle);
}

void EffekseerManagerDX12::Draw(
	ID3D12GraphicsCommandList* cmd,
	D3D12_CPU_DESCRIPTOR_HANDLE outputRtv,
	D3D12_CPU_DESCRIPTOR_HANDLE depthDsv)
{
	if (!m_initialized || !cmd || m_manager == nullptr || m_renderer == nullptr) return;
	if (m_memoryPool == nullptr || m_commandList == nullptr) return;

	CleanupShaderEffectHandles();
	UpdateCameraFromActive();
	m_memoryPool->NewFrame();

	// Default EffectはEffekseer本来のDraw順・Blendを維持する。
	if (outputRtv.ptr != 0)
	{
		cmd->OMSetRenderTargets(1, &outputRtv, FALSE, depthDsv.ptr != 0 ? &depthDsv : nullptr);
		SetRenderArea(cmd);
	}

	if (!BeginEffekseerCommandList(cmd)) return;
	m_renderer->BeginRendering();
	m_manager->Draw();

	// 専用RT/合成PSを作れない環境、または互換Draw(cmd)では特殊Effectも現在RTへ直接描画する。
	const bool canComposite =
		m_effectCompositeReady &&
		outputRtv.ptr != 0 &&
		m_effectShaderTexture.GetSrvGpuHandle().ptr != 0;
	if (!canComposite)
	{
		for (const Effekseer::Handle handle : m_effectShaderDrawOrder)
		{
			if (m_effectShaderSettings.find(handle) == m_effectShaderSettings.end()) continue;
			if (!m_manager->Exists(handle)) continue;
			m_manager->DrawHandle(handle);
		}
	}
	m_renderer->EndRendering();
	EndEffekseerCommandList();
	RestoreEngineDescriptorHeap(cmd);

	if (!canComposite) return;

	const FLOAT clearTransparent[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	// Draw順を変えず、連続して同じShader設定を持つHandleだけ同じRTパスへまとめる。
	// 同一Cueを複数再生した場合の全画面Composite回数を減らしつつ、
	// 毎フレームの一時vector確保も行わない。
	auto areSettingsEqual = [](const EffectCompositeShader::Settings& lhs,
		const EffectCompositeShader::Settings& rhs)
		{
			return lhs.mode == rhs.mode &&
				lhs.strength == rhs.strength &&
				lhs.param0 == rhs.param0 &&
				lhs.param1 == rhs.param1 &&
				lhs.color.x == rhs.color.x &&
				lhs.color.y == rhs.color.y &&
				lhs.color.z == rhs.color.z &&
				lhs.color.w == rhs.color.w;
		};

	size_t drawIndex = 0;
	while (drawIndex < m_effectShaderDrawOrder.size())
	{
		const Effekseer::Handle firstHandle = m_effectShaderDrawOrder[drawIndex];
		const auto firstSettingsIt = m_effectShaderSettings.find(firstHandle);
		if (firstSettingsIt == m_effectShaderSettings.end() || !m_manager->Exists(firstHandle))
		{
			++drawIndex;
			continue;
		}

		const EffectCompositeShader::Settings groupSettings = firstSettingsIt->second;
		m_effectShaderRT.Clear(clearTransparent, cmd);
		D3D12_CPU_DESCRIPTOR_HANDLE effectRtv = m_effectShaderRT.GetRtv();
		cmd->OMSetRenderTargets(1, &effectRtv, FALSE, depthDsv.ptr != 0 ? &depthDsv : nullptr);
		SetRenderArea(cmd);

		if (!BeginEffekseerCommandList(cmd))
		{
			break;
		}
		m_renderer->BeginRendering();

		for (; drawIndex < m_effectShaderDrawOrder.size(); ++drawIndex)
		{
			const Effekseer::Handle handle = m_effectShaderDrawOrder[drawIndex];
			const auto settingsIt = m_effectShaderSettings.find(handle);
			if (settingsIt == m_effectShaderSettings.end() || !m_manager->Exists(handle))
			{
				continue;
			}
			if (!areSettingsEqual(groupSettings, settingsIt->second))
			{
				break;
			}
			m_manager->DrawHandle(handle);
		}

		m_renderer->EndRendering();
		EndEffekseerCommandList();
		RestoreEngineDescriptorHeap(cmd);

		m_effectShaderRT.Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		(void)m_effectCompositeShader.Draw(
			cmd,
			&m_effectShaderTexture,
			outputRtv,
			static_cast<uint32_t>(m_width),
			static_cast<uint32_t>(m_height),
			groupSettings);
	}

	// 後続描画がsceneRT/depthをそのまま使える状態に戻す。
	cmd->OMSetRenderTargets(1, &outputRtv, FALSE, depthDsv.ptr != 0 ? &depthDsv : nullptr);
	SetRenderArea(cmd);
	RestoreEngineDescriptorHeap(cmd);
}

bool EffekseerManagerDX12::BeginEffekseerCommandList(ID3D12GraphicsCommandList* cmd)
{
	if (!cmd || m_commandList == nullptr || m_renderer == nullptr) return false;

	Dx12Device::Instance().InvalidateCbvSrvUavHeapCache();
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	EffekseerRendererDX12::BeginCommandList(m_commandList, cmd);
	m_renderer->SetCommandList(m_commandList);
	return true;
}

void EffekseerManagerDX12::EndEffekseerCommandList()
{
	if (m_commandList == nullptr) return;
	EffekseerRendererDX12::EndCommandList(m_commandList);
}

void EffekseerManagerDX12::RestoreEngineDescriptorHeap(ID3D12GraphicsCommandList* cmd)
{
	if (!cmd) return;
	Dx12Device::Instance().InvalidateCbvSrvUavHeapCache();
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
}

void EffekseerManagerDX12::SetRenderArea(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || m_width <= 0 || m_height <= 0) return;

	D3D12_VIEWPORT viewport{};
	viewport.TopLeftX = 0.0f;
	viewport.TopLeftY = 0.0f;
	viewport.Width = static_cast<float>(m_width);
	viewport.Height = static_cast<float>(m_height);
	viewport.MinDepth = 0.0f;
	viewport.MaxDepth = 1.0f;

	D3D12_RECT scissor{ 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
	cmd->RSSetViewports(1, &viewport);
	cmd->RSSetScissorRects(1, &scissor);
}

void EffekseerManagerDX12::CleanupShaderEffectHandles()
{
	if (m_manager == nullptr)
	{
		m_effectShaderSettings.clear();
		m_effectShaderDrawOrder.clear();
		return;
	}

	m_effectShaderDrawOrder.erase(
		std::remove_if(m_effectShaderDrawOrder.begin(), m_effectShaderDrawOrder.end(),
			[this](Effekseer::Handle handle)
			{
				const auto it = m_effectShaderSettings.find(handle);
				if (it != m_effectShaderSettings.end() && m_manager->Exists(handle)) return false;
				m_effectShaderSettings.erase(handle);
				return true;
			}),
		m_effectShaderDrawOrder.end());
}

void EffekseerManagerDX12::RemoveShaderEffectHandle(Effekseer::Handle handle)
{
	m_effectShaderSettings.erase(handle);
	m_effectShaderDrawOrder.erase(
		std::remove(m_effectShaderDrawOrder.begin(), m_effectShaderDrawOrder.end(), handle),
		m_effectShaderDrawOrder.end());
}

bool EffekseerManagerDX12::Preload(const std::string& fileName)
{
	if (!m_initialized || m_manager == nullptr) return false;
	return GetOrLoadEffect(fileName) != nullptr;
}

void EffekseerManagerDX12::Release(const std::string& fileName)
{
	const std::string key = ResolveEffectPath(fileName);
	auto it = m_effectCache.find(key);
	if (it != m_effectCache.end())
	{
		it->second.Reset();
		m_effectCache.erase(it);
	}
}

Effekseer::EffectRef EffekseerManagerDX12::GetOrLoadEffect(const std::string& fileName)
{
	const std::string fullPath = ResolveEffectPath(fileName);
	// The process-local EffectRef is the fastest path. Do not stat/write metadata on every Play().
	auto it = m_effectCache.find(fullPath);
	if (it != m_effectCache.end()) return it->second;

	const std::filesystem::path sourcePath = Win32PathUtils::Utf8ToFsPath(fullPath);
	const std::u16string u16 = Utf8ToUtf16(fullPath);

	auto effect = Effekseer::Effect::Create(m_manager, reinterpret_cast<const EFK_CHAR*>(u16.c_str()));
	if (effect == nullptr)
	{
#if defined(_DEBUG)
		std::string msg = "[Effekseer] Effect::Create failed: " + fullPath + "\n";
		OutputDebugStringA(msg.c_str());
#endif
		return nullptr;
	}

	// .efkefc is already an Effekseer runtime binary. Record the source itself as the
	// compiled runtime cache instead of creating a redundant second copy. .efk/.efkproj
	// are still registered as runtime-source for dependency/update bookkeeping.
	std::string ext = sourcePath.extension().string();
	std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	AssetMeta::CommitExternalCache(sourcePath, AssetMeta::AssetType::Effect,
		ext == ".efkefc" ? "compiled-effect" : "runtime-source",
		1u, sourcePath);

	m_effectCache.emplace(fullPath, effect);
	return effect;
}

Effekseer::Handle EffekseerManagerDX12::Play(const std::string& fileName,
	const DirectX::SimpleMath::Vector3& pos,
	float uniformScale,
	const DirectX::SimpleMath::Vector3& rotationRad,
	float speed)
{
	if (!m_initialized || m_manager == nullptr) return -1;

	auto effect = GetOrLoadEffect(fileName);
	if (effect == nullptr) return -1;

	Effekseer::Handle h = m_manager->Play(effect, pos.x, pos.y, pos.z);

	if (h >= 0)
	{
		m_manager->SetScale(h, uniformScale, uniformScale, uniformScale);
		m_manager->SetRotation(h, rotationRad.x, rotationRad.y, rotationRad.z);
		m_manager->SetSpeed(h, speed);
	}

	return h;
}

void EffekseerManagerDX12::Stop(Effekseer::Handle handle)
{
	if (!m_initialized || m_manager == nullptr) return;
	if (handle < 0) return;
	RemoveShaderEffectHandle(handle);
	m_manager->StopEffect(handle);
}

void EffekseerManagerDX12::StopAll()
{
	m_effectShaderSettings.clear();
	m_effectShaderDrawOrder.clear();
	if (!m_initialized || m_manager == nullptr) return;
	m_manager->StopAllEffects();
}

bool EffekseerManagerDX12::Exists(Effekseer::Handle handle)
{
	if (!m_initialized || m_manager == nullptr) return false;
	if (handle < 0) return false;
	return m_manager->Exists(handle);
}

void EffekseerManagerDX12::SetLocation(Effekseer::Handle handle, const DirectX::SimpleMath::Vector3& pos)
{
	if (!m_initialized || m_manager == nullptr) return;
	if (handle < 0) return;
	m_manager->SetLocation(handle, pos.x, pos.y, pos.z);
}

void EffekseerManagerDX12::SetRotation(Effekseer::Handle handle, const DirectX::SimpleMath::Vector3& rotationRad)
{
	if (!m_initialized || m_manager == nullptr) return;
	if (handle < 0) return;
	m_manager->SetRotation(handle, rotationRad.x, rotationRad.y, rotationRad.z);
}

void EffekseerManagerDX12::SetScale(Effekseer::Handle handle, float uniformScale)
{
	if (!m_initialized || m_manager == nullptr) return;
	if (handle < 0) return;
	const float scale = (std::max)(0.01f, uniformScale);
	m_manager->SetScale(handle, scale, scale, scale);
}

void EffekseerManagerDX12::SetSpeed(Effekseer::Handle handle, float speed)
{
	if (!m_initialized || m_manager == nullptr) return;
	if (handle < 0) return;
	m_manager->SetSpeed(handle, (std::max)(0.01f, speed));
}

void EffekseerManagerDX12::SetEffectShaderParameters(Effekseer::Handle handle,
	int effectShaderMode,
	float strength,
	float param0,
	float param1,
	const DirectX::SimpleMath::Vector4& effectColor)
{
	if (!m_initialized || m_manager == nullptr) return;
	if (handle < 0 || !m_manager->Exists(handle)) return;

	EffectCompositeShader::Settings settings{};
	settings.mode = (std::clamp)(effectShaderMode, 0, 5);
	settings.strength = (std::clamp)(std::isfinite(strength) ? strength : 1.0f, 0.0f, 1.0f);
	settings.param0 = std::isfinite(param0) ? param0 : 3.0f;
	settings.param1 = std::isfinite(param1) ? param1 : 1.0f;
	settings.color = DirectX::XMFLOAT4(
		(std::clamp)(std::isfinite(effectColor.x) ? effectColor.x : 1.0f, 0.0f, 1.0f),
		(std::clamp)(std::isfinite(effectColor.y) ? effectColor.y : 1.0f, 0.0f, 1.0f),
		(std::clamp)(std::isfinite(effectColor.z) ? effectColor.z : 1.0f, 0.0f, 1.0f),
		(std::clamp)(std::isfinite(effectColor.w) ? effectColor.w : 1.0f, 0.0f, 1.0f));

	if (settings.mode == 0)
	{
		// Defaultへ戻した瞬間からEffekseer本来の一括Drawへ復帰する。
		m_manager->SetAutoDrawing(handle, true);
		RemoveShaderEffectHandle(handle);
		return;
	}

	m_manager->SetAutoDrawing(handle, false);
	const bool isNewShaderHandle = m_effectShaderSettings.find(handle) == m_effectShaderSettings.end();
	m_effectShaderSettings[handle] = settings;
	if (isNewShaderHandle)
	{
		m_effectShaderDrawOrder.push_back(handle);
	}
}

void EffekseerManagerDX12::UpdateCameraFromActive()
{
	const Camera* cam = Camera::GetActiveCamera();
	if (cam == nullptr || m_renderer == nullptr) return;

	const auto& view = cam->GetCameraViewMatrix();
	const auto& proj = cam->GetProjMatrix();

	m_renderer->SetCameraMatrix(ToEfkMatrix(view));
	m_renderer->SetProjectionMatrix(ToEfkMatrix(proj));

}

Effekseer::Matrix44 EffekseerManagerDX12::ToEfkMatrix(const DirectX::SimpleMath::Matrix& m)
{
	Effekseer::Matrix44 out;
	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
		{
			out.Values[i][j] = m.m[i][j];
		}
	}
	return out;
}

std::u16string EffekseerManagerDX12::Utf8ToUtf16(const std::string& s)
{
	if (s.empty()) return {};

	int wlen = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
	std::wstring w(wlen, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], wlen);

	std::u16string u16;
	u16.resize(w.size());
	for (size_t i = 0; i < w.size(); ++i)
		u16[i] = static_cast<char16_t>(w[i]);

	return u16;
}


EffekseerManagerDX12& EffekseerManagerDX12::Instance()
{
	static EffekseerManagerDX12 instance;
	return instance;
}
