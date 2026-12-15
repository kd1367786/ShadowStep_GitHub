#include "StandardShader.h"
#include <cassert>
#include <cwchar>
#include <DirectXCollision.h>
#include <cstdlib>
#include <ppl.h>

#include "Framework/Graphics/Pipeline/ResourceStateUtil.h"
#include "Framework/Graphics/Device/D3D12MeshShaderSupport.h"
#include "Framework/Core/Logger.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Runtime/RuntimeSeeThrough.h"
#include "Framework/Graphics/Geometry/ModelRaycast.h"
#include <optional>
#include "Framework/Graphics/RayTracing/DxrReflection.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Core/FiniteMath.h"
#include "Framework/Graphics/RayTracing/DxrSceneRegistration.h"
#include "Framework/Graphics/Lighting/IblBaker.h"
#include "Framework/Graphics/Lighting/HdriLoader.h"

using namespace FiniteMath;
using namespace Lighting;
using namespace DxrSceneRegistration;


#pragma comment(lib, "d3dcompiler.lib")

namespace
{
	constexpr uint32_t kGlobalSrvDescriptorCapacity = 32768;
	constexpr uint32_t kMaterialDescriptorHeapCapacity = 262144;
	constexpr size_t kDefaultMaterialTableReserve = 8192;
	constexpr float kDefaultDirectionalLightIntensity = 1.45f;


	UINT PackTextureUvFlags(float rotationRadians, bool flipX, bool flipY, bool repeatEnabled, UINT repeatX, UINT repeatY)
	{
		// 画像貼り付けの向きは「画面に見える向き」で 0/90/180/270 の4通りに丸める。
		// 任意角度の sincos 回転だと、UV が 0..1 セル外へ出て画像が消えることがあるため、
		// Shader 側では必ず離散的なUV入れ替えだけで処理する。
		if (!std::isfinite(rotationRadians)) rotationRadians = 0.0f;

		constexpr float twoPi = 6.28318530717958647692f;
		float normalized = std::fmod(rotationRadians, twoPi);
		if (normalized < 0.0f) normalized += twoPi;

		const int quadrant = static_cast<int>(std::lround(normalized / (twoPi * 0.25f))) & 3;
		UINT flags = static_cast<UINT>(quadrant); // bit 0..1: 0=Normal, 1=Rotate 90 CW, 2=180, 3=Rotate 90 CCW.

		repeatX = std::clamp<UINT>(repeatX, 1u, 128u);
		repeatY = std::clamp<UINT>(repeatY, 1u, 128u);
		if (repeatEnabled) flags |= 0x00000004u; // bit 2: UV tile repeat。
		flags |= ((repeatX - 1u) & 0x7Fu) << 3u;  // bit 3..9: Repeat X - 1。
		flags |= ((repeatY - 1u) & 0x7Fu) << 10u; // bit 10..16: Repeat Y - 1。
		if (flipX) flags |= 0x00020000u; // bit 17: 見た目の左右反転。
		if (flipY) flags |= 0x00040000u; // bit 18: 見た目の上下反転。
		return flags;
	}

	bool TryGetMeshLocalBoundsMinMax(const Mesh* mesh, DirectX::XMFLOAT3& outMin, DirectX::XMFLOAT3& outMax)
	{
		if (!mesh)
		{
			return false;
		}

		// 頂点を更新した時に計算済みの AABB を使う。
		// 以前は描画のたびに CPU の全頂点を走査しており、風/草のように変形付きで大量に描くメッシュでは
		// 1フレームに数百万頂点（数十〜百数十MB）を読んで CPU 時間の大半を占めていた。
		if (mesh->HasLocalAabb())
		{
			outMin = mesh->GetLocalAabbMin();
			outMax = mesh->GetLocalAabbMax();
			return true;
		}

		const auto& vertices = mesh->GetCpuVertices();
		if (!vertices.empty())
		{
			DirectX::XMFLOAT3 mn = vertices.front().position;
			DirectX::XMFLOAT3 mx = vertices.front().position;
			for (const auto& v : vertices)
			{
				mn.x = (std::min)(mn.x, v.position.x);
				mn.y = (std::min)(mn.y, v.position.y);
				mn.z = (std::min)(mn.z, v.position.z);
				mx.x = (std::max)(mx.x, v.position.x);
				mx.y = (std::max)(mx.y, v.position.y);
				mx.z = (std::max)(mx.z, v.position.z);
			}
			outMin = mn;
			outMax = mx;
			return true;
		}

		if (mesh->HasBounds())
		{
			const DirectX::XMFLOAT3& c = mesh->GetBoundsCenter();
			const float r = (std::max)(mesh->GetBoundsRadius(), 1.0e-5f);
			outMin = DirectX::XMFLOAT3(c.x - r, c.y - r, c.z - r);
			outMax = DirectX::XMFLOAT3(c.x + r, c.y + r, c.z + r);
			return true;
		}

		return false;
	}

	StandardShader::PassType ResolvePassForMode(StandardShader::ShadingMode mode, bool isTrail)
	{
		switch (mode)
		{
		default:
		case StandardShader::ShadingMode::Lit:     return isTrail ? StandardShader::PassType::LitTrail : StandardShader::PassType::LitOpaque;
		case StandardShader::ShadingMode::UnLit:   return isTrail ? StandardShader::PassType::UnlitTrail : StandardShader::PassType::UnlitOpaque;
		case StandardShader::ShadingMode::Cartoon: return isTrail ? StandardShader::PassType::CartoonTrail : StandardShader::PassType::CartoonOpaque;
		case StandardShader::ShadingMode::Emit:    return isTrail ? StandardShader::PassType::EmitTrail : StandardShader::PassType::EmitOpaque;
		}
	}

	StandardShader::PassType ResolvePassForMaterial(const Material& material, StandardShader::ShadingMode fallbackMode, bool isTrail)
	{
		switch (material.GetShadingModel())
		{
		default:
		case Material::ShadingModel::Inherit: return ResolvePassForMode(fallbackMode, isTrail);
		case Material::ShadingModel::Lit:     return isTrail ? StandardShader::PassType::LitTrail : StandardShader::PassType::LitOpaque;
		case Material::ShadingModel::Unlit:   return isTrail ? StandardShader::PassType::UnlitTrail : StandardShader::PassType::UnlitOpaque;
		case Material::ShadingModel::Cartoon: return isTrail ? StandardShader::PassType::CartoonTrail : StandardShader::PassType::CartoonOpaque;
		// Bright は Unlit として通常描画する。
		// EmitOpaque/EmitTrail はブルームのマスク専用パスで、メイン描画では一切描かれない。
		// そこへ回すとオブジェクトが画面から消える。
		// 「光っている」見た目は、これに加えて isBright を立てて明るさ抽出へ乗せることで作る。
		case Material::ShadingModel::Bright:  return isTrail ? StandardShader::PassType::UnlitTrail : StandardShader::PassType::UnlitOpaque;
		}
	}

	StandardShader::PassType ToTransparentPass(StandardShader::PassType pass)
	{
		switch (pass)
		{
		case StandardShader::PassType::LitOpaque:     return StandardShader::PassType::LitTrail;
		case StandardShader::PassType::UnlitOpaque:   return StandardShader::PassType::UnlitTrail;
		case StandardShader::PassType::EmitOpaque:    return StandardShader::PassType::EmitTrail;
		case StandardShader::PassType::CartoonOpaque: return StandardShader::PassType::CartoonTrail;
		default: return pass;
		}
	}

	bool IsDxrSceneRegistrationPass(StandardShader::PassType pass)
	{
		// TLASには不透明なシーンジオメトリだけを登録する。
		// Trail / bright / velocity / shadow パスは別状態で再描画されるため、
		// DXRへ登録すると重複または非物理的な反射ヒットの原因になる。
		switch (pass)
		{
		case StandardShader::PassType::LitOpaque:
		case StandardShader::PassType::UnlitOpaque:
		case StandardShader::PassType::EmitOpaque:
		case StandardShader::PassType::CartoonOpaque:
			return true;
		default:
			return false;
		}
	}


	DirectX::XMFLOAT4 NormalizePlaneForMeshCulling(const DirectX::XMFLOAT4& p)
	{
		const float lenSq = p.x * p.x + p.y * p.y + p.z * p.z;
		if (lenSq <= 1.0e-12f || !std::isfinite(lenSq))
		{
			return DirectX::XMFLOAT4(0.0f, 0.0f, 1.0f, 1000000.0f);
		}

		const float invLen = 1.0f / std::sqrt(lenSq);
		return DirectX::XMFLOAT4(p.x * invLen, p.y * invLen, p.z * invLen, p.w * invLen);
	}

	void BuildWorldFrustumPlanesForMeshCulling(
		const DirectX::XMMATRIX& view,
		const DirectX::XMMATRIX& proj,
		DirectX::XMFLOAT4 outPlanes[6])
	{
		// C++側で view * proj から world空間の frustum 平面を作る。
		// HLSLでは meshlet の world-space sphere と plane-sphere test だけを行う。
		using namespace DirectX;

		const XMMATRIX viewProj = view * proj;
		XMFLOAT4X4 m{};
		XMStoreFloat4x4(&m, viewProj);

		// D3D depth range: 0..w。row-vector 用の列抽出形式。
		outPlanes[0] = NormalizePlaneForMeshCulling(XMFLOAT4(m._14 + m._11, m._24 + m._21, m._34 + m._31, m._44 + m._41)); // left
		outPlanes[1] = NormalizePlaneForMeshCulling(XMFLOAT4(m._14 - m._11, m._24 - m._21, m._34 - m._31, m._44 - m._41)); // right
		outPlanes[2] = NormalizePlaneForMeshCulling(XMFLOAT4(m._14 + m._12, m._24 + m._22, m._34 + m._32, m._44 + m._42)); // bottom
		outPlanes[3] = NormalizePlaneForMeshCulling(XMFLOAT4(m._14 - m._12, m._24 - m._22, m._34 - m._32, m._44 - m._42)); // top
		outPlanes[4] = NormalizePlaneForMeshCulling(XMFLOAT4(m._13,       m._23,       m._33,       m._43));       // near
		outPlanes[5] = NormalizePlaneForMeshCulling(XMFLOAT4(m._14 - m._13, m._24 - m._23, m._34 - m._33, m._44 - m._43)); // far
	}

	void ApplyMeshShaderFrustumCullingConstants(
		CameraConstantBuffer& camera,
		const DirectX::XMMATRIX& view,
		const DirectX::XMMATRIX& proj,
		float guardMargin = 0.25f)
	{
		BuildWorldFrustumPlanesForMeshCulling(view, proj, camera.frustumPlanes);
		camera.frustumCullParams = DirectX::XMFLOAT4(1.0f, (std::max)(guardMargin, 0.0f), 0.0f, 0.0f);
	}


}


namespace
{

	bool CompileStandardShaderFile(const std::wstring& path, const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& out)
	{
		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
		Microsoft::WRL::ComPtr<ID3DBlob> errors;
		HRESULT hr = CachedD3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, flags, 0, out.ReleaseAndGetAddressOf(), errors.ReleaseAndGetAddressOf());
		if (FAILED(hr))
		{
			if (errors) Debug::Logger::Instance().Error("StandardShader", "%s", static_cast<const char*>(errors->GetBufferPointer()));
			return false;
		}
		return true;
	}

	// 各 subresource (配列要素 × Mip) の RGBA32F 画素を、転送用バッファの footprint 位置へ詰める。
	// 画素数か行の幅が合わない subresource があれば false。
	bool FillIblUploadBuffer(ID3D12Resource* uploadBuffer, const IblFloatTexture& src,
		const std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT>& footprints)
	{
		BYTE* mapped = nullptr;
		D3D12_RANGE readRange{ 0, 0 };
		if (FAILED(uploadBuffer->Map(0, &readRange, reinterpret_cast<void**>(&mapped)))) return false;
		bool ok = true;
		for (UINT arrayIndex = 0; ok && arrayIndex < src.arraySize; ++arrayIndex)
		{
			for (UINT mip = 0; ok && mip < src.mipLevels; ++mip)
			{
				const UINT sub = arrayIndex * src.mipLevels + mip;
				const UINT mipW = (std::max)(1u, src.width >> mip);
				const UINT mipH = (std::max)(1u, src.height >> mip);
				const auto& pixels = src.subresources[sub];
				const UINT64 srcRowBytes = static_cast<UINT64>(mipW) * 4u * sizeof(float);
				if (pixels.size() != static_cast<UINT64>(mipW) * static_cast<UINT64>(mipH) * 4ull ||
					srcRowBytes > footprints[sub].Footprint.RowPitch)
				{
					ok = false;
					break;
				}
				for (UINT y = 0; y < mipH; ++y)
				{
					std::memcpy(
						mapped + footprints[sub].Offset + static_cast<UINT64>(y) * footprints[sub].Footprint.RowPitch,
						reinterpret_cast<const BYTE*>(pixels.data()) + static_cast<UINT64>(y) * srcRowBytes,
						srcRowBytes);
				}
			}
		}
		uploadBuffer->Unmap(0, nullptr);
		return ok;
	}

	// 転送用バッファから全 subresource をコピーし、Pixel Shader から読める状態にする。
	// Upload batch 中ならその CommandList に積み、そうでなければ単発で閉じる。
	bool RecordIblTextureUpload(ID3D12Resource* texture, const Microsoft::WRL::ComPtr<ID3D12Resource>& uploadBuffer,
		const std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT>& footprints)
	{
		Dx12Device& devMgr = Dx12Device::Instance();
		const bool autoClose = !devMgr.IsUploadBatchActive();
		ID3D12GraphicsCommandList* uploadCmd = autoClose ? nullptr : devMgr.GetUploadCmdListIfOpen();
		if (!uploadCmd) uploadCmd = devMgr.BeginUploadCommands();
		if (!uploadCmd) return false;
		devMgr.TrackUploadResource(uploadBuffer);

		for (UINT sub = 0; sub < static_cast<UINT>(footprints.size()); ++sub)
		{
			D3D12_TEXTURE_COPY_LOCATION dst{};
			dst.pResource = texture;
			dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			dst.SubresourceIndex = sub;
			D3D12_TEXTURE_COPY_LOCATION srcLoc{};
			srcLoc.pResource = uploadBuffer.Get();
			srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			srcLoc.PlacedFootprint = footprints[sub];
			uploadCmd->CopyTextureRegion(&dst, 0, 0, 0, &srcLoc, nullptr);
		}

		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = texture;
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
		uploadCmd->ResourceBarrier(1, &barrier);
		if (autoClose) devMgr.EndUploadCommands();
		return true;
	}

	// IBL 用の RGBA32F テクスチャ (2D 配列 または Cube) を GPU へ転送し、SRV を作る。
	bool UploadFloatTextureResource(
		ID3D12Device* device,
		const IblFloatTexture& src,
		D3D12_SRV_DIMENSION srvDimension,
		Microsoft::WRL::ComPtr<ID3D12Resource>& outResource,
		UINT& outSrvIndex)
	{
		if (!device || src.width == 0 || src.height == 0 || src.arraySize == 0 || src.mipLevels == 0) return false;
		if (src.subresources.size() != static_cast<size_t>(src.arraySize) * src.mipLevels) return false;

		D3D12_RESOURCE_DESC texDesc{};
		texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		texDesc.Width = src.width;
		texDesc.Height = src.height;
		texDesc.DepthOrArraySize = static_cast<UINT16>(src.arraySize);
		texDesc.MipLevels = static_cast<UINT16>(src.mipLevels);
		texDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
		texDesc.SampleDesc.Count = 1;
		texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		texDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

		D3D12_HEAP_PROPERTIES defaultHeap{};
		defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
		defaultHeap.CreationNodeMask = 1;
		defaultHeap.VisibleNodeMask = 1;
		if (FAILED(device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &texDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(outResource.ReleaseAndGetAddressOf()))))
			return false;

		const UINT subCount = src.arraySize * src.mipLevels;
		std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subCount);
		std::vector<UINT> numRows(subCount);
		std::vector<UINT64> rowSizes(subCount);
		UINT64 uploadSize = 0;
		device->GetCopyableFootprints(&texDesc, 0, subCount, 0, footprints.data(), numRows.data(), rowSizes.data(), &uploadSize);

		D3D12_RESOURCE_DESC uploadDesc{};
		uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		uploadDesc.Width = uploadSize;
		uploadDesc.Height = 1;
		uploadDesc.DepthOrArraySize = 1;
		uploadDesc.MipLevels = 1;
		uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
		uploadDesc.SampleDesc.Count = 1;
		uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		D3D12_HEAP_PROPERTIES uploadHeap{};
		uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
		uploadHeap.CreationNodeMask = 1;
		uploadHeap.VisibleNodeMask = 1;
		Microsoft::WRL::ComPtr<ID3D12Resource> uploadBuffer;
		if (FAILED(device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(uploadBuffer.ReleaseAndGetAddressOf()))))
			return false;

		if (!FillIblUploadBuffer(uploadBuffer.Get(), src, footprints)) return false;
		if (!RecordIblTextureUpload(outResource.Get(), uploadBuffer, footprints)) return false;

		outSrvIndex = gSrvAllocator.Allocate();
		if (outSrvIndex == UINT32_MAX) return false;
		D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = texDesc.Format;
		srv.ViewDimension = srvDimension;
		if (srvDimension == D3D12_SRV_DIMENSION_TEXTURECUBE) srv.TextureCube.MipLevels = src.mipLevels;
		else srv.Texture2D.MipLevels = src.mipLevels;
		device->CreateShaderResourceView(outResource.Get(), &srv, gSrvAllocator.GetCpuHandle(outSrvIndex));
		return true;
	}
}


// ------------------------------------------------------------
// StandardShader のHDRI非同期読み込み。
// ------------------------------------------------------------
struct StandardShader::HdriAsyncState
{
	struct Result
	{
		bool success = false;
		HdriSource source{};
		std::string status;
		uint64_t requestId = 0;
	};

	std::future<Result> future;
	std::atomic<bool> loading{ false };
	std::atomic<int> stage{ 0 };
	std::atomic<uint64_t> requestId{ 0 };
	std::string requestedPath;
};

StandardShader::StandardShader()
	: m_hdriAsync(std::make_unique<HdriAsyncState>())
{
}

StandardShader::~StandardShader()
{
	if (m_hdriAsync && m_hdriAsync->future.valid())
	{
		m_hdriAsync->future.wait();
	}
}


const char* StandardShader::GetMeshShaderPassName(MeshShaderPass pass)
{
	switch (pass)
	{
	case MeshShaderPass::Lit:          return "Lit";
	case MeshShaderPass::Shadow:       return "Shadow";
	case MeshShaderPass::ContactDepth: return "ContactDepth";
	case MeshShaderPass::Velocity:     return "Velocity";
	case MeshShaderPass::Unlit:        return "Unlit";
	case MeshShaderPass::Cartoon:      return "Cartoon";
	case MeshShaderPass::BrightMask:   return "BrightMask";
	default:                           return "Unknown";
	}
}

bool StandardShader::IsMeshShaderPassPsoReady(MeshShaderPass pass) const
{
	switch (pass)
	{
	case MeshShaderPass::Lit:          return IsLitMeshPsoReady();
	case MeshShaderPass::Shadow:       return IsShadowMeshPsoReady();
	case MeshShaderPass::ContactDepth: return IsContactDepthMeshPsoReady();
	case MeshShaderPass::Velocity:     return IsVelocityMeshPsoReady();
	case MeshShaderPass::Unlit:        return IsUnlitMeshPsoReady();
	case MeshShaderPass::Cartoon:      return IsCartoonMeshPsoReady();
	case MeshShaderPass::BrightMask:   return IsBrightMaskMeshPsoReady();
	default:                           return false;
	}
}

std::string StandardShader::GetMeshShaderStatus(MeshShaderPass pass) const
{
	std::string status;
	status.reserve(160);
	status += "[";
	status += GetMeshShaderPassName(pass);
	status += "] ";

	if (!IsMeshShaderEnabled())
	{
		status += "MeshShader disabled";
	}
	else if (!WasBuiltWithMeshShaderApi())
	{
		status += "MeshShader API unavailable in this build";
	}
	else if (!IsMeshShaderSupported())
	{
		status += "MeshShaderTier unsupported";
	}
	else if (!IsMeshShaderDxcFound())
	{
		status += "DXC missing";
	}
	else if (!IsMeshShaderPassPsoReady(pass))
	{
		status += "PSO not ready";
	}
	else
	{
		status += "ready";
	}

	const MeshShaderPassStats& stats = GetMeshShaderPassStats(pass);
	if (stats.lastFallbackReason != "-")
	{
		status += "; lastFallback=";
		status += stats.lastFallbackReason;
	}
	return status;
}

std::string StandardShader::GetMeshShaderDiagnostics() const
{
	std::string text;
	text.reserve(768);
	for (size_t i = 0; i < kMeshShaderPassCount; ++i)
	{
		const MeshShaderPass pass = static_cast<MeshShaderPass>(i);
		if (!text.empty()) text += "\n";
		text += GetMeshShaderStatus(pass);
	}
	return text;
}

namespace
{
	const char* ClassifyMeshShaderFallbackReason(const char* reason)
	{
		if (!reason || reason[0] == '\0') return "unknown fallback";
		if (std::strstr(reason, "disabled") || std::strstr(reason, "Disabled")) return "MeshShader disabled";
		if (std::strstr(reason, "Tier") || std::strstr(reason, "unsupported GPU")) return "MeshShaderTier unsupported";
		if (std::strstr(reason, "ID3D12GraphicsCommandList6") || std::strstr(reason, "CommandList6")) return "CommandList6 unavailable";
		if (std::strstr(reason, "DXC") || std::strstr(reason, "Dxc") || std::strstr(reason, "dxcompiler")) return "DXC missing";
		if (std::strstr(reason, "PSO") || std::strstr(reason, "BeginMesh")) return "PSO not ready";
		if (std::strstr(reason, "meshlet buffer")) return "meshlet buffer not ready";
		if (std::strstr(reason, "too small") || std::strstr(reason, "small")) return "meshlet batch too small";
		if (std::strstr(reason, "skinned")) return "skinned mesh unsupported";
		if (std::strstr(reason, "dynamic/deformed") || std::strstr(reason, "deformed")) return "dynamic/deformed mesh unsupported";
		if (std::strstr(reason, "transparent")) return "transparent pass unsupported";
		if (std::strstr(reason, "trail") || std::strstr(reason, "effect")) return "trail/effect pass unsupported";
		if (std::strstr(reason, "instance") || std::strstr(reason, "Instance")) return "instance count invalid";
		if (std::strstr(reason, "material") || std::strstr(reason, "bright main")) return "material unsupported";
		if (std::strstr(reason, "API") || std::strstr(reason, "build")) return "MeshShader API unavailable in this build";
		return reason;
	}

	const char* MeshShaderPassShortName(StandardShader::MeshShaderPass pass)
	{
		return StandardShader::GetMeshShaderPassName(pass);
	}

	bool NearlySameMatrix(const DirectX::XMFLOAT4X4& a, const DirectX::XMFLOAT4X4& b, float eps = 1.0e-5f)
	{
		const float* pa = &a._11;
		const float* pb = &b._11;
		for (int i = 0; i < 16; ++i)
		{
			if (std::fabs(pa[i] - pb[i]) > eps)
				return false;
		}
		return true;
	}
}


void StandardShader::BeginMeshShaderFrameStats()
{
	++m_meshShaderFrameIndex;
	m_meshShaderUsedLastFrame = false;
	m_meshShaderCommandList6AvailableLastFrame = false;
	m_meshShaderCandidateBatchesLastFrame = 0;
	m_meshShaderEligibleBatchesLastFrame = 0;
	m_meshShaderDispatchesLastFrame = 0;
	m_meshShaderFallbackBatchesLastFrame = 0;
	m_meshShaderDispatchedMeshletGroupsLastFrame = 0;
	m_meshShaderDispatchedInstancesLastFrame = 0;
	m_meshShaderSubmittedTrianglesLastFrame = 0;
	m_meshShaderLastFallbackReason = "-";
	for (MeshShaderPassStats& stats : m_meshShaderPassStats)
	{
		stats = MeshShaderPassStats{};
	}
	m_meshShaderLodStats = MeshShaderLodStats{};
	m_activeMeshShaderLod = 0;
	m_activeMeshShaderForcedLod = UINT32_MAX;
	m_activeMeshShaderShadowLodBias = 0.0f;
	m_activeMeshShaderLodSwitchDistance[0] = 0.0f;
	m_activeMeshShaderLodSwitchDistance[1] = 25.0f;
	m_activeMeshShaderLodSwitchDistance[2] = 60.0f;
	m_activeMeshShaderLodHysteresis = 4.0f;
	m_activeMeshShaderLodSelectionNote = "LOD0 base model";
	m_shadowMeshShaderDiagnostics = ShadowMeshShaderDiagnostics{};
	m_velocityMeshShaderDiagnostics = VelocityMeshShaderDiagnostics{};
}

void StandardShader::AddMeshShaderCandidate(MeshShaderPass pass)
{
	++m_meshShaderCandidateBatchesLastFrame;
	m_meshShaderPassStats[MeshShaderPassIndex(pass)].candidateBatches++;
}

void StandardShader::AddMeshShaderEligible(MeshShaderPass pass)
{
	++m_meshShaderEligibleBatchesLastFrame;
	m_meshShaderPassStats[MeshShaderPassIndex(pass)].eligibleBatches++;
}

bool StandardShader::TryGetSceneCameraPosition(DirectX::XMFLOAT3& outPosition) const
{
	if (!m_hasSceneCameraCache)
	{
		return false;
	}
	if (!IsFiniteFloat3(m_sceneCameraCache.cameraPosition))
	{
		return false;
	}
	outPosition = m_sceneCameraCache.cameraPosition;
	return true;
}

void StandardShader::SetMeshShaderLodSelectionForNextDraw(
	uint32_t selectedLod,
	uint32_t forcedMode,
	float shadowLodBias,
	const float switchDistance[3],
	float transitionHysteresis,
	const char* selectionNote)
{
	m_activeMeshShaderLod = (std::min)(selectedLod, 2u);
	m_activeMeshShaderForcedLod = (forcedMode <= 2u) ? forcedMode : UINT32_MAX;
	m_activeMeshShaderShadowLodBias = shadowLodBias;
	m_activeMeshShaderLodSwitchDistance[0] = switchDistance ? switchDistance[0] : 0.0f;
	m_activeMeshShaderLodSwitchDistance[1] = switchDistance ? switchDistance[1] : 25.0f;
	m_activeMeshShaderLodSwitchDistance[2] = switchDistance ? switchDistance[2] : 60.0f;
	m_activeMeshShaderLodHysteresis = (std::max)(0.0f, transitionHysteresis);
	m_activeMeshShaderLodSelectionNote = (selectionNote && selectionNote[0] != '\0') ? selectionNote : "LOD selection active";

	m_meshShaderLodStats.selectedLod = m_activeMeshShaderLod;
	m_meshShaderLodStats.forcedMode = m_activeMeshShaderForcedLod;
	m_meshShaderLodStats.shadowLodBias = m_activeMeshShaderShadowLodBias;
	m_meshShaderLodStats.switchDistance[0] = m_activeMeshShaderLodSwitchDistance[0];
	m_meshShaderLodStats.switchDistance[1] = m_activeMeshShaderLodSwitchDistance[1];
	m_meshShaderLodStats.switchDistance[2] = m_activeMeshShaderLodSwitchDistance[2];
	m_meshShaderLodStats.transitionHysteresis = m_activeMeshShaderLodHysteresis;
	m_meshShaderLodStats.lastSelection = m_activeMeshShaderLodSelectionNote;
}

void StandardShader::ClearMeshShaderLodSelectionForNextDraw()
{
	static constexpr float kDefaultSwitchDistance[3] = { 0.0f, 25.0f, 60.0f };
	SetMeshShaderLodSelectionForNextDraw(0, UINT32_MAX, 0.0f, kDefaultSwitchDistance, 4.0f, "LOD0 base model");
}

void StandardShader::ApplyCurrentMeshShaderLodSelection(PendingInstance& inst) const
{
	inst.selectedLod = (std::min)(m_activeMeshShaderLod, 2u);
	inst.forcedLod = m_activeMeshShaderForcedLod;
	inst.shadowLodBias = m_activeMeshShaderShadowLodBias;
	inst.lodSwitchDistance[0] = m_activeMeshShaderLodSwitchDistance[0];
	inst.lodSwitchDistance[1] = m_activeMeshShaderLodSwitchDistance[1];
	inst.lodSwitchDistance[2] = m_activeMeshShaderLodSwitchDistance[2];
	inst.lodHysteresis = m_activeMeshShaderLodHysteresis;
	inst.lodSelectionNote = m_activeMeshShaderLodSelectionNote;
}

void StandardShader::AddMeshShaderLodCandidate(MeshShaderPass pass, const Mesh& mesh, UINT instanceCount)
{
	AddMeshShaderLodCandidate(
		pass,
		mesh,
		instanceCount,
		m_activeMeshShaderLod,
		m_activeMeshShaderForcedLod,
		m_activeMeshShaderShadowLodBias,
		m_activeMeshShaderLodSwitchDistance,
		m_activeMeshShaderLodHysteresis,
		m_activeMeshShaderLodSelectionNote);
}

void StandardShader::AddMeshShaderLodCandidate(
	MeshShaderPass pass,
	const Mesh& mesh,
	UINT instanceCount,
	uint32_t selectedLod,
	uint32_t forcedMode,
	float shadowLodBias,
	const float switchDistance[3],
	float transitionHysteresis,
	const std::string& selectionNote)
{
	const uint32_t lod = (std::min)(selectedLod, 2u);
	m_meshShaderLodStats.selectedLod = lod;
	m_meshShaderLodStats.forcedMode = (forcedMode <= 2u) ? forcedMode : UINT32_MAX;
	m_meshShaderLodStats.shadowLodBias = shadowLodBias;
	m_meshShaderLodStats.switchDistance[0] = switchDistance ? switchDistance[0] : 0.0f;
	m_meshShaderLodStats.switchDistance[1] = switchDistance ? switchDistance[1] : 25.0f;
	m_meshShaderLodStats.switchDistance[2] = switchDistance ? switchDistance[2] : 60.0f;
	m_meshShaderLodStats.transitionHysteresis = (std::max)(0.0f, transitionHysteresis);
	m_meshShaderLodStats.lodDrawCount[lod] += instanceCount;
	m_meshShaderLodStats.meshletGroupsPerLod[lod] += static_cast<uint64_t>(mesh.GetMeshletCount(lod)) * static_cast<uint64_t>(instanceCount);
	m_meshShaderLodStats.trianglesPerLod[lod] += static_cast<uint64_t>(mesh.GetMeshletTriangleCount(lod)) * static_cast<uint64_t>(instanceCount);
	// 全バッチ x 全パス x Shadowカスケードで呼ばれるため、内容が変わった時だけ文字列を組み立てる。
	if (m_lodSelectionTextPass != static_cast<int>(pass) || m_lodSelectionTextNote != selectionNote)
	{
		m_lodSelectionTextPass = static_cast<int>(pass);
		m_lodSelectionTextNote = selectionNote;
		m_meshShaderLodStats.lastSelection = std::string(MeshShaderPassShortName(pass)) + " -> " + selectionNote;
	}
}

void StandardShader::AddMeshShaderDispatchStats(MeshShaderPass pass, const Mesh& mesh, UINT instanceCount)
{
	AddMeshShaderDispatchStats(pass, mesh, instanceCount, 0);
}

void StandardShader::AddMeshShaderDispatchStats(MeshShaderPass pass, const Mesh& mesh, UINT instanceCount, uint32_t meshletLodLevel)
{
	m_meshShaderUsedLastFrame = true;
	++m_meshShaderDispatchesLastFrame;
	const uint64_t meshletGroups = static_cast<uint64_t>(mesh.GetMeshletCount(meshletLodLevel)) * static_cast<uint64_t>(instanceCount);
	const uint64_t triangles = static_cast<uint64_t>(mesh.GetMeshletTriangleCount(meshletLodLevel)) * static_cast<uint64_t>(instanceCount);
	m_meshShaderDispatchedMeshletGroupsLastFrame += meshletGroups;
	m_meshShaderDispatchedInstancesLastFrame += static_cast<uint64_t>(instanceCount);
	m_meshShaderSubmittedTrianglesLastFrame += triangles;

	MeshShaderPassStats& stats = m_meshShaderPassStats[MeshShaderPassIndex(pass)];
	++stats.dispatches;
	stats.meshletGroups += meshletGroups;
	stats.instances += static_cast<uint64_t>(instanceCount);
	stats.triangles += triangles;

	if (pass == MeshShaderPass::Velocity)
	{
		++m_velocityMeshShaderDiagnostics.meshShaderDispatches;
	}
}

void StandardShader::AddMeshShaderFallback(MeshShaderPass pass, const char* reason)
{
	++m_meshShaderFallbackBatchesLastFrame;

	MeshShaderPassStats& stats = m_meshShaderPassStats[MeshShaderPassIndex(pass)];
	++stats.fallbackBatches;
	// 大量の通常描画 batch があるフレームで、同じ文字列代入を何十回も行わない。
	// ImGuiには pass ごとの代表理由だけ出せれば十分。理由文字列も必要な時だけ組み立てる。
	const bool needPassReason = (stats.lastFallbackReason == "-") || (m_meshShaderLastFallbackReason == "-");
	if (needPassReason)
	{
		const char* classified = ClassifyMeshShaderFallbackReason(reason);
		std::string passReason;
		passReason.reserve(96);
		passReason += "[";
		passReason += GetMeshShaderPassName(pass);
		passReason += "] ";
		passReason += classified;

		if (stats.lastFallbackReason == "-")
		{
			stats.lastFallbackReason = passReason;
		}
		if (m_meshShaderLastFallbackReason == "-")
		{
			m_meshShaderLastFallbackReason = passReason;
		}
	}

	if (pass == MeshShaderPass::Velocity)
	{
		++m_velocityMeshShaderDiagnostics.indexedFallbacks;
	}
}

void StandardShader::ResetVelocityMeshShaderPassStats()
{
	m_velocityMeshShaderCandidateBatchesLastPass = 0;
	m_velocityMeshShaderEligibleBatchesLastPass = 0;
	m_velocityMeshShaderDispatchesLastPass = 0;
	m_velocityMeshShaderFallbackBatchesLastPass = 0;
	m_velocityMeshShaderLastFallbackReason = "-";
	m_meshShaderPassStats[MeshShaderPassIndex(MeshShaderPass::Velocity)] = MeshShaderPassStats{};
}

void StandardShader::AddVelocityMeshShaderFallback(const char* reason)
{
	++m_velocityMeshShaderFallbackBatchesLastPass;
	AddMeshShaderFallback(MeshShaderPass::Velocity, reason);
	if (m_velocityMeshShaderLastFallbackReason == "-")
	{
		m_velocityMeshShaderLastFallbackReason = m_meshShaderPassStats[MeshShaderPassIndex(MeshShaderPass::Velocity)].lastFallbackReason;
	}
}

// Mesh Shader が実際に使われたか (ACTIVE) と、その理由。
void StandardShader::ResolveMeshShaderActiveState(const char*& outActive, const char*& outReason) const
{
	outActive = "NO";
	outReason = "no candidate batch";
	if (!IsMeshShaderEnabled()) outReason = "disabled by UI";
	else if (!IsMeshShaderSupported()) outReason = "GPU/API not supported";
	else if (!IsMeshShaderReady()) outReason = "PSO not ready";
	else if (m_meshShaderDispatchesLastFrame > 0) { outActive = "YES"; outReason = "DispatchMesh executed"; }
	else if (m_velocityMeshShaderDispatchesLastPass > 0) { outActive = "YES"; outReason = "Velocity DispatchMesh executed"; }
	else if (m_meshShaderEligibleBatchesLastFrame > 0) outReason = "eligible batch existed, but DispatchMesh did not execute";
	else if (m_meshShaderCandidateBatchesLastFrame > 0) outReason = "all candidates fell back to indexed draw";
}

// パスごとの内訳・LOD・影/Velocity の診断行。
void StandardShader::AppendMeshShaderDetailLog(std::string& log) const
{
	log += "[MeshShader][PassStats]";
	for (size_t i = 0; i < kMeshShaderPassCount; ++i)
	{
		const MeshShaderPassStats& stats = m_meshShaderPassStats[i];
		log += " ";
		log += GetMeshShaderPassName(static_cast<MeshShaderPass>(i));
		log += "={candidate=" + std::to_string(stats.candidateBatches);
		log += " eligible=" + std::to_string(stats.eligibleBatches);
		log += " dispatch=" + std::to_string(stats.dispatches);
		log += " fallback=" + std::to_string(stats.fallbackBatches);
		log += " reason=\"" + stats.lastFallbackReason + "\"}";
	}
	log += "\n[MeshShader][LOD] selected=LOD" + std::to_string(m_meshShaderLodStats.selectedLod) + " draw={";
	for (int lod = 0; lod < 3; ++lod)
	{
		if (lod != 0) log += ", ";
		log += "LOD" + std::to_string(lod) + "=" + std::to_string(m_meshShaderLodStats.lodDrawCount[lod]);
	}
	log += "} note=\"" + m_meshShaderLodStats.lastSelection + "\"\n";
	log += "[MeshShader][ShadowCheck] frustum=";
	log += m_shadowMeshShaderDiagnostics.usesLightFrustumCulling ? "light-cascade" : "unknown";
	log += " status=\"" + m_shadowMeshShaderDiagnostics.lastStatus + "\"\n";
	log += "[MeshShader][VelocityCheck] prevViewProj=";
	log += m_velocityMeshShaderDiagnostics.hasPrevViewProj ? "yes" : "no";
	log += " renderSize=";
	log += m_velocityMeshShaderDiagnostics.renderSizeValid ? "valid" : "invalid";
	log += " candidates=" + std::to_string(m_velocityMeshShaderDiagnostics.candidateInstances);
	log += " samePrevWorld=" + std::to_string(m_velocityMeshShaderDiagnostics.missingPrevWorldInstances);
	log += " status=\"" + m_velocityMeshShaderDiagnostics.lastStatus + "\"\n";
}

// 状態変化の判定キー。dispatch 数や fallback 数はカリングや描画対象で細かく揺れるため入れない。
// ACTIVE/ready/fallback 理由が変わった時だけ出す。
std::string StandardShader::BuildMeshShaderLogStateKey(const char* activeText, const char* activeReason,
	const MeshShaderSelectionSettings& meshPolicy) const
{
	std::string key;
	key.reserve(512);
	key += activeText;
	key += ":";
	key += activeReason;
	key += IsMeshShaderEnabled() ? ":E1" : ":E0";
	key += IsMeshShaderReady() ? ":R1" : ":R0";
	key += IsVelocityMeshPsoReady() ? ":V1" : ":V0";
	key += IsUnlitMeshPsoReady() ? ":UN1" : ":UN0";
	key += IsCartoonMeshPsoReady() ? ":C1" : ":C0";
	key += IsBrightMaskMeshPsoReady() ? ":B1" : ":B0";
	key += IsContactDepthMeshPsoReady() ? ":CD1" : ":CD0";
	key += m_meshShaderUsedLastFrame ? ":U1" : ":U0";
	key += ":G" + std::to_string(meshPolicy.minMeshletGroups);
	key += ":T" + std::to_string(meshPolicy.minSubmittedTriangles);
	key += ":MI" + std::to_string(meshPolicy.minInstancesForMediumMesh);
	key += ":MT" + std::to_string(meshPolicy.mediumMeshTriangleThreshold);
	key += ":" + GetMeshShaderStatus();
	key += ":" + m_meshShaderLastFallbackReason;
	for (size_t i = 0; i < kMeshShaderPassCount; ++i)
	{
		const MeshShaderPassStats& stats = m_meshShaderPassStats[i];
		// 件数そのものは毎フレーム揺れる（草の区画数などで変わる）ので、キーには「使ったか」だけを入れる。
		// 件数まで入れるとほぼ毎フレーム2KBのログを書き出し、それ自体が重くなっていた。
		key += ":P" + std::to_string(i);
		key += (stats.dispatches > 0) ? ":D1" : ":D0";
		key += (stats.fallbackBatches > 0) ? ":F1" : ":F0";
		key += ":R" + stats.lastFallbackReason;
	}
	key += (m_velocityMeshShaderDispatchesLastPass > 0) ? ":V1" : ":V0";
	key += ":VF" + m_velocityMeshShaderLastFallbackReason;
	return key;
}

void StandardShader::EmitMeshShaderFrameLog(bool force)
{
	// Visual Studio の「出力」ウィンドウと EngineCore のログへ、
	// 実際に Mesh Shader が使われたかを判定しやすい1行ログとして出す。
	const bool requestedLogNow = m_meshShaderForceLogNextFrame;
	const bool startupFrame = (m_meshShaderFrameIndex == 1ull);
	// 毎フレームのログ出力はノイズが多い。
	// 既定では、起動直後 / 状態変化 / Log Now / 明示的 force の時だけ出す。
	if (!force && !requestedLogNow && !m_meshShaderLogEnabled && !startupFrame) return;

	const MeshShaderSelectionSettings meshPolicy = GetMeshShaderSelectionSettings();
	const char* activeText = nullptr;
	const char* activeReason = nullptr;
	ResolveMeshShaderActiveState(activeText, activeReason);
	const auto yesNo = [](bool value) { return value ? "yes" : "no"; };

	char buf[2048]{};
	std::snprintf(buf, sizeof(buf),
		"[MeshShader][ACTIVE=%s] frame=%llu reason=\"%s\" enabled=%s supported=%s ready=%s used=%s api=%s dxc=%s tier=%s(%d) cmdList6=%s litPso=%s shadowDepthPso=%s shadowAlphaPso=%s velocityPso=%s unlitPso=%s cartoonPso=%s brightMaskPso=%s contactDepthPso=%s candidateBatches=%u eligible=%u dispatches=%u meshletGroups=%llu instances=%llu triangles=%llu indexedFallback=%u fallback=\"%s\" velocity={candidate=%u eligible=%u dispatches=%u fallback=%u reason=\"%s\"} policy={groups>=%u triangles>=%u mediumInst>=%u mediumTris>=%u} status=\"%s\"\n",
		activeText,
		static_cast<unsigned long long>(m_meshShaderFrameIndex),
		activeReason,
		yesNo(IsMeshShaderEnabled()),
		yesNo(IsMeshShaderSupported()),
		yesNo(IsMeshShaderReady()),
		yesNo(m_meshShaderUsedLastFrame),
		yesNo(WasBuiltWithMeshShaderApi()),
		yesNo(WasBuiltWithDxcApi()),
		GetMeshShaderTierName().c_str(),
		GetMeshShaderTierValue(),
		yesNo(m_meshShaderCommandList6AvailableLastFrame),
		yesNo(IsLitMeshPsoReady()),
		yesNo(IsShadowMeshDepthOnlyPsoReady()),
		yesNo(IsShadowMeshAlphaClipPsoReady()),
		yesNo(IsVelocityMeshPsoReady()),
		yesNo(IsUnlitMeshPsoReady()),
		yesNo(IsCartoonMeshPsoReady()),
		yesNo(IsBrightMaskMeshPsoReady()),
		yesNo(IsContactDepthMeshPsoReady()),
		m_meshShaderCandidateBatchesLastFrame,
		m_meshShaderEligibleBatchesLastFrame,
		m_meshShaderDispatchesLastFrame,
		static_cast<unsigned long long>(m_meshShaderDispatchedMeshletGroupsLastFrame),
		static_cast<unsigned long long>(m_meshShaderDispatchedInstancesLastFrame),
		static_cast<unsigned long long>(m_meshShaderSubmittedTrianglesLastFrame),
		m_meshShaderFallbackBatchesLastFrame,
		m_meshShaderLastFallbackReason.c_str(),
		m_velocityMeshShaderCandidateBatchesLastPass,
		m_velocityMeshShaderEligibleBatchesLastPass,
		m_velocityMeshShaderDispatchesLastPass,
		m_velocityMeshShaderFallbackBatchesLastPass,
		m_velocityMeshShaderLastFallbackReason.c_str(),
		meshPolicy.minMeshletGroups,
		meshPolicy.minSubmittedTriangles,
		meshPolicy.minInstancesForMediumMesh,
		meshPolicy.mediumMeshTriangleThreshold,
		GetMeshShaderStatus().c_str());

	m_meshShaderLastFrameLog = buf;
	AppendMeshShaderDetailLog(m_meshShaderLastFrameLog);

	std::string stateKey = BuildMeshShaderLogStateKey(activeText, activeReason, meshPolicy);
	const bool stateChanged = (stateKey != m_meshShaderLastOutputState);
	if (force || requestedLogNow || startupFrame || (m_meshShaderLogEnabled && stateChanged))
	{
		Debug::Logger::Instance().Info("MeshShader", "%s", m_meshShaderLastFrameLog.c_str());
		m_meshShaderLastOutputFrame = m_meshShaderFrameIndex;
		m_meshShaderLastOutputState = std::move(stateKey);
	}
	m_meshShaderForceLogNextFrame = false;
}

bool StandardShader::BeginLoadHdriEnvironmentAsync(const std::string& pathUtf8)
{
	if (!m_hdriAsync)
	{
		m_hdriAsync = std::make_unique<HdriAsyncState>();
	}

	if (pathUtf8.empty())
	{
		m_lastHdriStatus = "No HDRI path was specified.";
		return false;
	}

	// ここで UpdateHdriEnvironmentAsync() を呼ばない。この関数はImGuiから呼ばれるため、
	// 現在フレームのコマンドリストが開いたままGPUリソースを適用すると、
	// ランタイムHDRI切り替えが固まる可能性がある。アプリ側が UpdateHdriEnvironmentAsync() を
	// BeginFrame() 前の安全なタイミングで1フレームに1回pollする。
	if (m_hdriAsync->loading.load())
	{
		m_lastHdriStatus = "HDRI is already loading. Wait for the current load to finish.";
		return false;
	}

	const uint64_t requestId = m_hdriAsync->requestId.fetch_add(1) + 1;
	m_hdriAsync->requestedPath = pathUtf8;
	m_hdriAsync->stage.store(1);
	m_hdriAsync->loading.store(true);
	m_lastHdriStatus = "HDRI loading started in background. The editor will stay responsive.";

	try
	{
		// エディタが結果を待っている読み込みなので High。stage は m_hdriAsync が持ち、
		// Term / デストラクタが future の完了を待つので、ジョブより先に消えることはない。
		std::atomic<int>* stage = &m_hdriAsync->stage;
		m_hdriAsync->future = JobSystem::Instance().RunBackgroundTask("HdriLoad", BackgroundPriority::High,
			[pathUtf8, requestId, stage]() -> HdriAsyncState::Result
		{
			HdriAsyncState::Result result{};
			result.requestId = requestId;
			try
			{
				HdriSource newSource{};
				std::string status;
				if (!LoadRadianceHdriDownsampled(pathUtf8, kRuntimeMaxStoredHdriWidth, newSource, status, stage))
				{
					result.status = status.empty() ? "HDRI fast RGBE load failed." : status;
					return result;
				}

				result.source = std::move(newSource);
				result.success = true;
				result.status = status;
				return result;
			}
			catch (const std::exception& e)
			{
				result.status = std::string("HDRI worker exception: ") + e.what();
				if (stage) stage->store(-1);
				return result;
			}
			catch (...)
			{
				result.status = "HDRI worker unknown exception.";
				if (stage) stage->store(-1);
				return result;
			}
		});
	}
	catch (const std::system_error& e)
	{
		m_hdriAsync->loading.store(false);
		m_hdriAsync->stage.store(-1);
		m_lastHdriStatus = std::string("Failed to start HDRI background task: ") + e.what();
		return false;
	}
	catch (const std::exception& e)
	{
		m_hdriAsync->loading.store(false);
		m_hdriAsync->stage.store(-1);
		m_lastHdriStatus = std::string("Failed to start HDRI background task: ") + e.what();
		return false;
	}

	return true;
}

void StandardShader::UpdateHdriEnvironmentAsync()
{
	if (!m_hdriAsync || !m_hdriAsync->future.valid())
		return;

	using namespace std::chrono_literals;
	if (m_hdriAsync->future.wait_for(0ms) != std::future_status::ready)
	{
		const int stage = m_hdriAsync->stage.load();
		switch (stage)
		{
		case 1: m_lastHdriStatus = "Opening HDRI with fast RGBE loader..."; break;
		case 2: m_lastHdriStatus = "Decoding HDRI scanlines in background..."; break;
		case 3: m_lastHdriStatus = "Creating small HDRI preview source in background..."; break;
		case 4: m_lastHdriStatus = "HDRI CPU decode finished. Waiting for main-thread preview apply..."; break;
		default: m_lastHdriStatus = "HDRI background task is running..."; break;
		}
		return;
	}

	HdriAsyncState::Result result;
	try
	{
		result = m_hdriAsync->future.get();
	}
	catch (const std::future_error&)
	{
		// 終了処理中に JobSystem がジョブを捨てた（broken_promise）。
		m_hdriAsync->loading.store(false);
		m_hdriAsync->stage.store(-1);
		m_lastHdriStatus = "HDRI load was cancelled.";
		return;
	}
	m_hdriAsync->loading.store(false);

	if (result.requestId != m_hdriAsync->requestId.load())
	{
		m_lastHdriStatus = "Ignored an old HDRI load request.";
		return;
	}

	if (!result.success || !result.source.valid)
	{
		m_hdriAsync->stage.store(-1);
		m_lastHdriStatus = result.status.empty() ? "HDRI load failed." : result.status;
		return;
	}

	m_hdri = std::move(result.source);

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev)
	{
		m_hdriAsync->stage.store(0);
		m_lastHdriStatus = "HDRI loaded on CPU, but D3D12 device was not ready.";
		return;
	}

	m_lastHdriStatus = "Applying HDRI preview resources on main thread...";
	if (!Dx12Device::Instance().WaitForGpu(1000))
	{
		m_hdriAsync->stage.store(-1);
		m_lastHdriStatus = "HDRI CPU load finished, but GPU did not become idle within 1 second. Try Apply again after a frame.";
		return;
	}

	const uint64_t applyStart = NowMsForHdriLog();
	const bool ok = InitIblResources(dev, true);
	const uint64_t applyMs = NowMsForHdriLog() - applyStart;
	m_hdriAsync->stage.store(ok ? 0 : -1);
	if (ok)
	{
		m_lastHdriStatus = "HDRI applied as fast preview. Press Rebuild Real IBL Maps for higher quality reflections. Apply ms=" + std::to_string(applyMs);
	}
	else
	{
		m_lastHdriStatus = "HDRI loaded, but preview resource creation failed. Procedural/analytic fallback may be used.";
	}
}

bool StandardShader::IsHdriEnvironmentLoading() const
{
	return m_hdriAsync && m_hdriAsync->loading.load();
}

// ------------------------------------------------------------
	// ------------------------------------------------------------
bool StandardShader::MaterialTableHeap::Init(ID3D12Device* dev, UINT descriptorCount)
{
	if (!dev) return false;
	if (descriptorCount < 8) descriptorCount = 8;

	D3D12_DESCRIPTOR_HEAP_DESC hd{};
	hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	hd.NumDescriptors = descriptorCount;
	hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

	HRESULT hr = dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(heap.ReleaseAndGetAddressOf()));
	if (FAILED(hr)) return false;

	incSize = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	capacity = descriptorCount;
	cursor = 0;
	return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE StandardShader::MaterialTableHeap::AllocateCpu(UINT count)
{
	assert(heap && "MaterialTableHeap is not initialized.");
	assert(count > 0);
	assert(cursor + count <= capacity && "MaterialTableHeap overflow. Increase capacity.");

	D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap->GetCPUDescriptorHandleForHeapStart();
	cpu.ptr += static_cast<UINT64>(cursor) * static_cast<UINT64>(incSize);
	cursor += count;
	return cpu;
}

D3D12_CPU_DESCRIPTOR_HANDLE StandardShader::MaterialTableHeap::AllocateReservedCpu(UINT count)
{
	D3D12_CPU_DESCRIPTOR_HANDLE cpu = AllocateCpu(count);
	reservedCount = cursor;
	return cpu;
}

void StandardShader::RefreshHzbDescriptor()
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev || !m_materialHeap.GetHeap() || m_hzbSrvCpu.ptr == 0) return;

	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Format = DXGI_FORMAT_R32_FLOAT;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MostDetailedMip = 0;
	srv.Texture2D.MipLevels = (m_hzbResource && m_hzbMipCount > 0) ? m_hzbMipCount : 1;
	srv.Texture2D.PlaneSlice = 0;
	srv.Texture2D.ResourceMinLODClamp = 0.0f;

	// m_hzbResource が null のときは null descriptor になる。
	// Mesh Shader 側は t38 を常に宣言しているので、無効時でも必ず何か作っておく。
	dev->CreateShaderResourceView(m_hzbResource, &srv, m_hzbSrvCpu);
}

void StandardShader::BindHzbTable(ID3D12GraphicsCommandList* cmd) const
{
	if (!cmd || !m_materialHeap.GetHeap()) return;
	cmd->SetGraphicsRootDescriptorTable(kRootParamHzbTable, m_hzbSrvGpu);
}

void StandardShader::ApplyHzbCullingConstants(CameraConstantBuffer& camera) const
{
	camera.hzbViewProjection = m_hzbViewProjT;
	camera.hzbParams = m_hzbParams;
	// frustumCullParams.z が HZB カリングの有効フラグ。
	// シャドウカメラなど別視点の pass では立てないこと（HZB はメインカメラ視点のため）。
	camera.frustumCullParams.z = m_hzbCullingEnabled ? 1.0f : 0.0f;
}

// シースルーはプレイヤーカメラで見ている時だけ。ステージ開始の見渡し演出や
// 演出用の別カメラで描いている間は、穴を開ける意味がないので無効にする。
static bool IsSeeThroughViewCamera(const RuntimeSeeThrough::Settings& s, const DirectX::XMFLOAT3& renderCamPos)
{
	const float dx = s.viewPosition.x - renderCamPos.x;
	const float dy = s.viewPosition.y - renderCamPos.y;
	const float dz = s.viewPosition.z - renderCamPos.z;
	return dx * dx + dy * dy + dz * dz < 0.75f * 0.75f;
}

void StandardShader::ApplySeeThroughConstants(CameraConstantBuffer& camera) const
{
	RuntimeSeeThrough::Settings s{};
	if (RuntimeSeeThrough::GetActive(s) && IsSeeThroughViewCamera(s, camera.cameraPosition))
	{
		camera.seeThrough0 = DirectX::XMFLOAT4(s.target.x, s.target.y, s.target.z, s.strength);
		camera.seeThrough1 = DirectX::XMFLOAT4(s.radius, s.floorHeight, s.softness, s.minAlpha);
	}
	else
	{
		// 強さ 0 なら画素側は素通りする。
		camera.seeThrough0 = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		camera.seeThrough1 = DirectX::XMFLOAT4(1.0f, -1.0e9f, 0.5f, 1.0f);
	}
}

void StandardShader::UpdateLightTileMasks()
{
	using namespace DirectX;
	auto& masks = m_lightData.lightTileMasks;
	const int lightCount = std::clamp(m_lightData.lightCount, 0, kMaxLights);
	const uint32_t allLights = (lightCount >= 32) ? 0xFFFFFFFFu : ((1u << lightCount) - 1u);

	uint32_t readability = 0;
	uint32_t shadowCasters = 0;
	for (int i = 0; i < lightCount; ++i)
	{
		const PointLight& light = m_lightData.lights[i];
		if (light.range > 0.0f && (light.dangerReadabilityStrength > 1.0e-4f || light.shadowReadabilityStrength > 1.0e-4f))
			readability |= 1u << i;
		if (i > 0 && light.shadowStrength > 0.0f && light.intensity > 0.0f)
			shadowCasters |= 1u << i;
	}
	m_lightData.lightTileParams[0] = readability;
	m_lightData.lightTileParams[1] = shadowCasters;

	XMMATRIX viewProj;
	if (!GetSceneViewProjRaw(viewProj))
	{
		// カメラが無い時は全ライトを全マスへ入れる（従来と同じ結果になる）。
		std::fill(std::begin(masks), std::end(masks), allLights);
		m_cbLight.Update(m_lightData, m_activeFrame);
		return;
	}

	std::fill(std::begin(masks), std::end(masks), 0u);
	XMFLOAT4X4 m;
	XMStoreFloat4x4(&m, viewProj);
	// 行ベクトル (clip = p * VP) なので列が clip.x / y / w を作る。
	const XMFLOAT4 cx(m._11, m._21, m._31, m._41);
	const XMFLOAT4 cy(m._12, m._22, m._32, m._42);
	const XMFLOAT4 cw(m._14, m._24, m._34, m._44);

	// clip 軸 = ndc * w の平面から球の中心までの符号付き距離。マスの境目をまたぐかどうかを見る。
	const auto signedDistance = [&cw](const XMFLOAT4& axis, float ndc, const XMFLOAT3& p)
	{
		const float a = axis.x - cw.x * ndc;
		const float b = axis.y - cw.y * ndc;
		const float c = axis.z - cw.z * ndc;
		const float d = axis.w - cw.w * ndc;
		return (a * p.x + b * p.y + c * p.z + d) / (std::max)(std::sqrt(a * a + b * b + c * c), 1.0e-8f);
	};
	// 球が「lo 側の境目より内側」かつ「hi 側の境目より内側」に少しでも入るマスのビットを立てる。
	const auto overlapBits = [&](const XMFLOAT4& axis, int count, const XMFLOAT3& p, float radius)
	{
		uint32_t bits = 0;
		float previous = signedDistance(axis, -1.0f, p);
		for (int i = 0; i < count; ++i)
		{
			const float next = signedDistance(axis, -1.0f + 2.0f * static_cast<float>(i + 1) / static_cast<float>(count), p);
			if (previous >= -radius && next <= radius) bits |= 1u << i;
			previous = next;
		}
		return bits;
	};

	const float wLength = (std::max)(std::sqrt(cw.x * cw.x + cw.y * cw.y + cw.z * cw.z), 1.0e-8f);
	for (int i = 0; i < lightCount; ++i)
	{
		const PointLight& light = m_lightData.lights[i];
		const uint32_t lightBit = 1u << i;
		if (light.range < 0.0f)
		{
			// 平行光は画面全体に届く。
			for (uint32_t& mask : masks) mask |= lightBit;
			continue;
		}

		// 計算誤差で縁が欠けないように少しだけ膨らませる。
		const XMFLOAT3& p = light.position;
		const float radius = light.range * 1.01f + 0.02f;
		if ((cw.x * p.x + cw.y * p.y + cw.z * p.z + cw.w) / wLength < -radius) continue; // 丸ごとカメラの後ろ

		const uint32_t columns = overlapBits(cx, kLightTileCountX, p, radius);
		const uint32_t rows = overlapBits(cy, kLightTileCountY, p, radius);
		if (columns == 0 || rows == 0) continue;
		for (int y = 0; y < kLightTileCountY; ++y)
		{
			// ndc の y は上向き、画面のマスは上から数える。
			if ((rows & (1u << (kLightTileCountY - 1 - y))) == 0u) continue;
			for (int x = 0; x < kLightTileCountX; ++x)
				if ((columns & (1u << x)) != 0u) masks[y * kLightTileCountX + x] |= lightBit;
		}
	}
	m_cbLight.Update(m_lightData, m_activeFrame);
}

bool StandardShader::GetSceneViewProjRaw(DirectX::XMMATRIX& outViewProj) const
{
	if (!m_hasSceneViewProjRaw) return false;

	const DirectX::XMMATRIX view = DirectX::XMLoadFloat4x4(&m_sceneViewRaw);
	const DirectX::XMMATRIX proj = DirectX::XMLoadFloat4x4(&m_sceneProjRaw);
	const DirectX::XMMATRIX viewProj = DirectX::XMMatrixMultiply(view, proj);
	if (!IsFiniteMatrix(viewProj)) return false;

	outViewProj = viewProj;
	return true;
}

void StandardShader::SetHzbOcclusion(
	ID3D12Resource* hzbResource,
	uint32_t hzbWidth,
	uint32_t hzbHeight,
	uint32_t hzbMipCount,
	const DirectX::XMMATRIX& hzbViewProj,
	bool enable,
	float conservativeScale)
{
	const bool usable =
		enable && hzbResource != nullptr &&
		hzbWidth > 0 && hzbHeight > 0 && hzbMipCount > 0 &&
		IsFiniteMatrix(hzbViewProj);

	ID3D12Resource* wantedResource = usable ? hzbResource : nullptr;
	const uint32_t wantedMips = usable ? hzbMipCount : 0;
	if (wantedResource != m_hzbResource || wantedMips != m_hzbMipCount)
	{
		m_hzbResource = wantedResource;
		m_hzbMipCount = wantedMips;
		RefreshHzbDescriptor();
	}

	m_hzbCullingEnabled = usable;

	if (usable)
	{
		DirectX::XMStoreFloat4x4(&m_hzbViewProjT, DirectX::XMMatrixTranspose(hzbViewProj));
		m_hzbParams = DirectX::XMFLOAT4(
			static_cast<float>(hzbMipCount),
			static_cast<float>(hzbWidth),
			static_cast<float>(hzbHeight),
			(std::max)(conservativeScale, 1.0f));
	}
	else
	{
		DirectX::XMStoreFloat4x4(&m_hzbViewProjT, DirectX::XMMatrixTranspose(DirectX::XMMatrixIdentity()));
		m_hzbParams = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
	}
}

D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::MaterialTableHeap::CpuToGpu(D3D12_CPU_DESCRIPTOR_HANDLE cpu) const
{
	D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap->GetGPUDescriptorHandleForHeapStart();
	D3D12_CPU_DESCRIPTOR_HANDLE cpuStart = heap->GetCPUDescriptorHandleForHeapStart();
	UINT64 delta = cpu.ptr - cpuStart.ptr;
	gpu.ptr += delta;
	return gpu;
}


D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::GetMaterialTable(
	const Texture* baseTexture,
	const Texture* normalTexture,
	const Texture* heightTexture,
	const Texture* metallicRoughnessTexture,
	const Texture* occlusionTexture,
	const Texture* emissiveTexture)
{
	constexpr UINT kNeed = 12;
	if (!m_materialHeap.GetHeap() || !Dx12Device::Instance().GetDevice())
	{
		D3D12_GPU_DESCRIPTOR_HANDLE nullHandle{};
		return nullHandle;
	}

	auto resolveSrv = [](const Texture* tex, UINT fallbackIndex) -> UINT
	{
		return (tex && tex->GetSrvIndex() != UINT32_MAX) ? tex->GetSrvIndex() : fallbackIndex;
	};

	UINT baseIndex = (baseTexture && baseTexture->GetSrvIndex() != UINT32_MAX)
		? baseTexture->GetSrvIndex()
		: m_shadowSrvIndex;
	if (baseIndex == UINT32_MAX) baseIndex = 0;

	const UINT shadowIndex = (m_shadowSrvIndex != UINT32_MAX) ? m_shadowSrvIndex : baseIndex;
	const UINT normalIndex = resolveSrv(normalTexture, baseIndex);
	const UINT heightIndex = resolveSrv(heightTexture, baseIndex);
	const UINT metallicRoughnessIndex = resolveSrv(metallicRoughnessTexture, baseIndex);
	const UINT occlusionIndex = resolveSrv(occlusionTexture, baseIndex);
	const UINT emissiveIndex = resolveSrv(emissiveTexture, baseIndex);
	const UINT environmentIndex = (m_ibl.environmentSrvIndex != UINT32_MAX) ? m_ibl.environmentSrvIndex : baseIndex;
	const UINT irradianceIndex = (m_ibl.irradianceSrvIndex != UINT32_MAX) ? m_ibl.irradianceSrvIndex : baseIndex;
	const UINT prefilteredIndex = (m_ibl.prefilteredSrvIndex != UINT32_MAX) ? m_ibl.prefilteredSrvIndex : baseIndex;
	const UINT brdfLutIndex = (m_ibl.brdfLutSrvIndex != UINT32_MAX) ? m_ibl.brdfLutSrvIndex : baseIndex;
	const UINT pointShadowIndex = (m_pointShadowSrvIndex != UINT32_MAX) ? m_pointShadowSrvIndex : shadowIndex;

	auto makeTexturePtr = [](const Texture* tex, UINT resolvedIndex) -> uintptr_t
	{
		return (tex && tex->GetSrvIndex() == resolvedIndex) ? reinterpret_cast<uintptr_t>(tex) : 0u;
	};
	auto makeResourcePtr = [](const Texture* tex, UINT resolvedIndex) -> uintptr_t
	{
		return (tex && tex->GetSrvIndex() == resolvedIndex) ? reinterpret_cast<uintptr_t>(tex->GetResource()) : 0u;
	};
	auto makeRevision = [](const Texture* tex, UINT resolvedIndex) -> uint64_t
	{
		return (tex && tex->GetSrvIndex() == resolvedIndex) ? tex->GetRevision() : 0ull;
	};

	MaterialTableKey key{};
	key.baseSrvIndex = baseIndex;
	key.shadowSrvIndex = shadowIndex;
	key.normalSrvIndex = normalIndex;
	key.heightSrvIndex = heightIndex;
	key.metallicRoughnessSrvIndex = metallicRoughnessIndex;
	key.occlusionSrvIndex = occlusionIndex;
	key.emissiveSrvIndex = emissiveIndex;
	key.environmentSrvIndex = environmentIndex;
	key.irradianceSrvIndex = irradianceIndex;
	key.prefilteredSrvIndex = prefilteredIndex;
	key.brdfLutSrvIndex = brdfLutIndex;
	key.baseTexturePtr = makeTexturePtr(baseTexture, baseIndex);
	key.normalTexturePtr = makeTexturePtr(normalTexture, normalIndex);
	key.heightTexturePtr = makeTexturePtr(heightTexture, heightIndex);
	key.metallicRoughnessTexturePtr = makeTexturePtr(metallicRoughnessTexture, metallicRoughnessIndex);
	key.occlusionTexturePtr = makeTexturePtr(occlusionTexture, occlusionIndex);
	key.emissiveTexturePtr = makeTexturePtr(emissiveTexture, emissiveIndex);
	key.baseResourcePtr = makeResourcePtr(baseTexture, baseIndex);
	key.normalResourcePtr = makeResourcePtr(normalTexture, normalIndex);
	key.heightResourcePtr = makeResourcePtr(heightTexture, heightIndex);
	key.metallicRoughnessResourcePtr = makeResourcePtr(metallicRoughnessTexture, metallicRoughnessIndex);
	key.occlusionResourcePtr = makeResourcePtr(occlusionTexture, occlusionIndex);
	key.emissiveResourcePtr = makeResourcePtr(emissiveTexture, emissiveIndex);
	key.baseRevision = makeRevision(baseTexture, baseIndex);
	key.normalRevision = makeRevision(normalTexture, normalIndex);
	key.heightRevision = makeRevision(heightTexture, heightIndex);
	key.metallicRoughnessRevision = makeRevision(metallicRoughnessTexture, metallicRoughnessIndex);
	key.occlusionRevision = makeRevision(occlusionTexture, occlusionIndex);
	key.emissiveRevision = makeRevision(emissiveTexture, emissiveIndex);

	auto it = m_materialTableCache.find(key);
	if (it != m_materialTableCache.end())
	{
		return it->second;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE dst0 = m_materialHeap.AllocateCpu(kNeed);
	D3D12_GPU_DESCRIPTOR_HANDLE gpu0 = m_materialHeap.CpuToGpu(dst0);

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	D3D12_CPU_DESCRIPTOR_HANDLE dst = dst0;
	const UINT srvIndices[kNeed] =
	{
		baseIndex,
		shadowIndex,
		normalIndex,
		heightIndex,
		metallicRoughnessIndex,
		occlusionIndex,
		emissiveIndex,
		environmentIndex,
		irradianceIndex,
		prefilteredIndex,
		brdfLutIndex,
		pointShadowIndex,
	};

	for (UINT i = 0; i < kNeed; ++i)
	{
		dev->CopyDescriptorsSimple(1, dst, gSrvAllocator.GetCpuHandle(srvIndices[i]), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		dst.ptr += static_cast<UINT64>(m_materialHeap.incSize);
	}

	m_materialTableCache.emplace(key, gpu0);
	return gpu0;
}


void StandardShader::ReleaseIblResources()
{
	if (m_ibl.environmentSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_ibl.environmentSrvIndex);
		m_ibl.environmentSrvIndex = UINT32_MAX;
	}
	if (m_ibl.irradianceSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_ibl.irradianceSrvIndex);
		m_ibl.irradianceSrvIndex = UINT32_MAX;
	}
	if (m_ibl.prefilteredSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_ibl.prefilteredSrvIndex);
		m_ibl.prefilteredSrvIndex = UINT32_MAX;
	}
	if (m_ibl.brdfLutSrvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_ibl.brdfLutSrvIndex);
		m_ibl.brdfLutSrvIndex = UINT32_MAX;
	}

	m_ibl.environmentCube.Reset();
	m_ibl.irradianceCube.Reset();
	m_ibl.prefilteredCube.Reset();
	m_ibl.brdfLut.Reset();
	m_ibl.valid = false;
	m_lightData.useIblMaps = 0;
	m_materialTableCache.clear();
}

bool StandardShader::InitIblResources(ID3D12Device* dev, bool previewOnly)
{
	if (!dev) return false;

	ReleaseIblResources();

	//
	const StandardShader::HdriSource* hdri = m_hdri.valid ? &m_hdri : nullptr;
	const bool preview = previewOnly && hdri;
	const UINT environmentSize = preview ? kPreviewEnvironmentCubeSize : kRuntimeEnvironmentCubeSize;
	const UINT irradianceSize = preview ? kPreviewIrradianceCubeSize : kRuntimeIrradianceCubeSize;
	const UINT prefilteredSize = preview ? kPreviewPrefilteredCubeSize : kRuntimePrefilteredCubeSize;
	const UINT prefilteredMipCount = preview ? kPreviewPrefilteredMipCount : kRuntimePrefilteredMipCount;
	const UINT brdfLutSize = preview ? kPreviewBrdfLutSize : kRuntimeBrdfLutSize;

	IblFloatTexture environment{};
	IblFloatTexture irradiance{};
	IblFloatTexture prefiltered{};
	IblFloatTexture brdf{};
	const std::uint64_t iblCacheKey = BuildGeneratedIblCacheKey(m_lightData, hdri, preview);
	bool loadedGeneratedCache = TryLoadGeneratedIblCache(iblCacheKey, environment, irradiance, prefiltered, brdf);
	if (loadedGeneratedCache)
	{
		loadedGeneratedCache =
			environment.width == environmentSize && environment.height == environmentSize && environment.arraySize == 6u && environment.mipLevels == 1u &&
			irradiance.width == irradianceSize && irradiance.height == irradianceSize && irradiance.arraySize == 6u && irradiance.mipLevels == 1u &&
			prefiltered.width == prefilteredSize && prefiltered.height == prefilteredSize && prefiltered.arraySize == 6u && prefiltered.mipLevels == prefilteredMipCount &&
			brdf.width == brdfLutSize && brdf.height == brdfLutSize && brdf.arraySize == 1u && brdf.mipLevels == 1u;
	}
	if (!loadedGeneratedCache)
	{
		environment = GenerateEnvironmentCube(m_lightData, hdri, environmentSize);
		irradiance = GenerateIrradianceCube(m_lightData, hdri, irradianceSize);
		prefiltered = GeneratePrefilteredCube(m_lightData, hdri, prefilteredSize, prefilteredMipCount);
		brdf = GenerateBrdfLut(brdfLutSize);
		StoreGeneratedIblCache(iblCacheKey, environment, irradiance, prefiltered, brdf);
	}

	bool ok = true;
	ok = ok && UploadFloatTextureResource(dev, environment, D3D12_SRV_DIMENSION_TEXTURECUBE, m_ibl.environmentCube, m_ibl.environmentSrvIndex);
	ok = ok && UploadFloatTextureResource(dev, irradiance, D3D12_SRV_DIMENSION_TEXTURECUBE, m_ibl.irradianceCube, m_ibl.irradianceSrvIndex);
	ok = ok && UploadFloatTextureResource(dev, prefiltered, D3D12_SRV_DIMENSION_TEXTURECUBE, m_ibl.prefilteredCube, m_ibl.prefilteredSrvIndex);
	ok = ok && UploadFloatTextureResource(dev, brdf, D3D12_SRV_DIMENSION_TEXTURE2D, m_ibl.brdfLut, m_ibl.brdfLutSrvIndex);

	if (!ok)
	{
		Debug::Logger::Instance().Warn("StandardShader", "Failed to create real IBL resources. Falling back to analytic IBL.");
		ReleaseIblResources();
		return false;
	}

	m_ibl.valid = true;
	m_lightData.useIblMaps = 1;
	m_lightData.iblPadding = 1.0f;
	m_lightData.pbrMaxReflectionLod = static_cast<float>((preview ? kPreviewPrefilteredMipCount : kRuntimePrefilteredMipCount) - 1u);
	m_materialTableCache.clear();
	if (m_materialHeap.GetHeap())
	{
		m_materialHeap.Rewind();
	}
	return true;
}

bool StandardShader::InitSkyboxPipeline(ID3D12Device* dev)
{
	if (!dev || !m_rootSignature) return false;

	Microsoft::WRL::ComPtr<ID3DBlob> vs;
	Microsoft::WRL::ComPtr<ID3DBlob> ps;
	if (!CompileStandardShaderFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Skybox/Skybox_VS.hlsl", "main", "vs_5_0", vs))
		return false;
	if (!CompileStandardShaderFile(L"EngineCore/Scr/Framework/Shader/StandardShader/Skybox/Skybox_PS.hlsl", "main", "ps_5_0", ps))
		return false;

	GraphicsPipelineDesc desc{};
	desc.inputElements = nullptr;
	desc.inputElementCount = 0;
	desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
	desc.dsvFormat = DXGI_FORMAT_D32_FLOAT;
	desc.numRenderTargets = 1;
	desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	desc.cullMode = D3D12_CULL_MODE_NONE;
	// 空は遠平面（z=1）に描く。深度テストだけ有効にして、先に深度プリパスで埋まった画素（物の裏）は
	// 重い空のピクセルシェーダーを走らせずに捨てる（Early-Z）。深度は書かない。
	desc.depthMode = DepthMode::ZWriteDisable;
	desc.blendMode = BlendMode::Opaque;

	return CreateGraphicsPipelineState(dev, m_rootSignature.Get(), desc, vs.Get(), ps.Get(), m_skyboxPso);
}

void StandardShader::DrawSkybox(ID3D12GraphicsCommandList* cmd)
{
	if (!cmd || !m_skyboxEnabled || !m_ibl.valid || !m_skyboxPso)
		return;

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSignature.Get());
	BindHzbTable(cmd);
	cmd->SetGraphicsRootConstantBufferView(0, m_cbCamera.GetGpuAddress(CameraCBIndex(m_activeFrame, 0)));
	cmd->SetGraphicsRootConstantBufferView(2, m_cbLight.GetGpuAddress(m_activeFrame));
	cmd->SetGraphicsRootDescriptorTable(3, GetMaterialTable(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr));
	cmd->SetPipelineState(m_skyboxPso.Get());
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->DrawInstanced(3, 1, 0, 0);

	// 空の上に、宇宙の天体（glTF）を遠平面の深度で重ねる。
	DrawSkyBodies(cmd);
}

void StandardShader::TrackAnimatedDetailUv(const PendingInstance& inst)
{
	constexpr float kAnimatedUvEpsilon = 1.0e-6f;
	if (std::fabs(inst.detailUvScrollSpeed.x) > kAnimatedUvEpsilon ||
		std::fabs(inst.detailUvScrollSpeed.y) > kAnimatedUvEpsilon)
	{
		m_hasAnimatedDetailUvThisFrame = true;
	}
}

void StandardShader::Begin()
{
	ID3D12GraphicsCommandList* cmd = Dx12Device::Instance().GetCmdList();
	auto resolveViewportSize = [&]() -> std::pair<UINT, UINT>
		{
			if (m_outputWidth != 0 && m_outputHeight != 0)
				return { (UINT)m_outputWidth, (UINT)m_outputHeight };
			return { Dx12Device::Instance().GetWidth(), Dx12Device::Instance().GetHeight() };
		};
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!cmd || !dev) return;

	m_pending.clear();
	m_directBatches.clear();
	m_directObjectData.clear();
	m_batches.clear();
	m_objectData.clear();
	m_hasAnimatedDetailUvThisFrame = false;
	m_hasObjectVelocityCandidateThisFrame = false;

	// フレームごとの安全カウンタをリセットする。
	m_droppedPendingThisFrame = 0;
	if (m_dropWarnCooldown > 0) --m_dropWarnCooldown;

	// 多数のインスタンス（例: obj_instan）を含むシーンで重い再確保を避ける。
	// 再確保のスパイクは、生成直後にフリーズのように見えることがある。
	static const size_t kDefaultReserve = 4096;
	const size_t reservePending = (std::max)(kDefaultReserve, m_reserveHintPending);
	const size_t reserveObj = (std::max)(kDefaultReserve, m_reserveHintObjectData);
	const size_t reserveDirectObj = (std::max)(kDefaultReserve, m_reserveHintDirectObjectData);
	const size_t reserveDirectBatch = (std::max)(static_cast<size_t>(256), m_reserveHintDirectBatches);
	if (m_pending.capacity() < reservePending) m_pending.reserve(reservePending);
	if (m_batches.capacity() < reservePending) m_batches.reserve(reservePending);
	if (m_objectData.capacity() < reserveObj)  m_objectData.reserve(reserveObj);
	if (m_directBatches.capacity() < reserveDirectBatch) m_directBatches.reserve(reserveDirectBatch);
	if (m_directObjectData.capacity() < reserveDirectObj) m_directObjectData.reserve(reserveDirectObj);

	// ルートシグネチャを設定する。
	cmd->SetGraphicsRootSignature(m_rootSignature.Get());

	// 呼び出し側が指定していない場合は既定の出力先を使う。
	if (!m_hasOutputTargets)
	{
		m_outputRtv = Dx12Device::Instance().GetCurrentBackBufferRTV();
		m_outputDsv = Dx12Device::Instance().GetDepthStencilView();
		m_hasOutputTargets = (m_outputRtv.ptr != 0);
	}

	switch (m_mode)
	{
	default:
	case ShadingMode::Lit:
		m_currentPass = PassType::LitOpaque;
		m_litShader.Begin(cmd);
		break;
	case ShadingMode::UnLit:
		m_currentPass = PassType::UnlitOpaque;
		m_unlitShader.Begin(cmd);
		break;
	case ShadingMode::Cartoon:
		m_currentPass = PassType::CartoonOpaque;
		m_cartoonShader.Begin(cmd);
		break;
	case ShadingMode::Emit:
		m_currentPass = PassType::EmitOpaque;
		m_unlitShader.Begin(cmd);
		break;
	}


	// r[|[g / VU[
	auto [vpW, vpH] = resolveViewportSize();
	D3D12_VIEWPORT vp{};
	vp.TopLeftX = 0.0f;
	vp.TopLeftY = 0.0f;
	vp.Width = static_cast<float>(vpW);
	vp.Height = static_cast<float>(vpH);
	vp.MinDepth = 0.0f;
	vp.MaxDepth = 1.0f;
	cmd->RSSetViewports(1, &vp);

	D3D12_RECT sc{};
	sc.left = 0;
	sc.top = 0;
	sc.right = static_cast<LONG>(vpW);
	sc.bottom = static_cast<LONG>(vpH);
	cmd->RSSetScissorRects(1, &sc);

	// ビューポート / シザー / CB を更新する。
	// フレームインデックスを取得する。
	m_activeFrame = Dx12Device::Instance().GetFrameIndex();
	// このframe indexが再利用された時点で、同じslotの古いObjectData bufferは解放してよい。
	// resizeした瞬間にReleaseしないことで、GPU待ちによる実行中フリーズを避ける。
	m_retiredObjectBuffers[m_activeFrame].clear();

	// --- 安全リセット（bright 状態がフレームをまたいで漏れないようにする）---
	m_brightScopeDepth = 0;
	m_editorOutlineScopeDepth = 0;
	m_auraScopeDepth = 0;
	m_dissolveScopeDepth = 0;
	m_brightEmissiveAdd = 0.0f;
	// オブジェクト単位の影受け設定が漏れないよう、毎フレーム既定値に戻す。
	m_currShadowReceiveStrength = 1.0f;
	m_currShadowSoftness = 1.0f;
	ClearBrightMaskTargets();
	m_boneCbCursor = 0;
	m_bonePalettePerModelData.clear();
	m_bonePalettePerModelWork.clear();

	if (m_hasSceneCameraCache)
	{
		CameraConstantBuffer sceneCam = m_sceneCameraCache;
		sceneCam.currentJitterPixels = m_currJitterPx;
		sceneCam.previousJitterPixels = m_prevJitterPx;
		sceneCam.renderSize = { static_cast<float>(vpW), static_cast<float>(vpH) };
		sceneCam.invRenderSize = {
			(vpW > 0) ? 1.0f / static_cast<float>(vpW) : 0.0f,
			(vpH > 0) ? 1.0f / static_cast<float>(vpH) : 0.0f
		};
		// SetCamera() から Begin() までの間に HZB が差し替わることがあるので、ここで取り直す。
		ApplyHzbCullingConstants(sceneCam);
		ApplySeeThroughConstants(sceneCam);

		const uint32_t sceneCamIdx = CameraCBIndex(m_activeFrame, 0);
		m_cbCamera.Update(sceneCam, sceneCamIdx);
		m_sceneCameraCache = sceneCam;
	}

	cmd->SetGraphicsRootConstantBufferView(0, m_cbCamera.GetGpuAddress(m_activeFrame * kCameraCBSlotsPerFrame + 0));
	cmd->SetGraphicsRootConstantBufferView(2, m_cbLight.GetGpuAddress(m_activeFrame));

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	// ヒープ切り替えは descriptor table のバインドを無効化するので、必ず後ろで張り直す。
	BindHzbTable(cmd);
}

void StandardShader::SetMeshDeformParams(
	const DirectX::XMFLOAT4& deform0,
	const DirectX::XMFLOAT4& deform1,
	const DirectX::XMFLOAT4& deform2,
	const DirectX::XMFLOAT4& deform3,
	const DirectX::XMFLOAT4& deform4,
	const DirectX::XMFLOAT4& deform5,
	const DirectX::XMFLOAT4& windMask,
	int deformTargetPart,
	uint64_t deformTargetPartMask)
{
	m_currMeshDeform0 = deform0;
	m_currMeshDeform1 = deform1;
	m_currMeshDeform2 = deform2;
	m_currMeshDeform3 = deform3;
	m_currMeshDeform4 = deform4;
	m_currMeshDeform5 = deform5;
	m_currMeshDeformWindMask = windMask;
	m_currMeshDeformTargetPart = deformTargetPart;
	m_currMeshDeformTargetPartMask = deformTargetPartMask;
}

void StandardShader::ClearMeshDeformParams()
{
	m_currMeshDeform0 = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
	m_currMeshDeform1 = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
	m_currMeshDeform2 = DirectX::XMFLOAT4(1.0f, 1.0f, 0.0f, 0.0f);
	m_currMeshDeform3 = DirectX::XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f);
	m_currMeshDeform4 = DirectX::XMFLOAT4(0.18f, 0.02f, 0.35f, 0.0f);
	m_currMeshDeform5 = DirectX::XMFLOAT4(0.0f, 24.0f, 72.0f, 0.035f);
	m_currMeshDeformWindMask = DirectX::XMFLOAT4(0.0f, 0.0f, 1.35f, 1.0f);
	m_currMeshDeformTargetPart = -1;
	m_currMeshDeformTargetPartMask = (std::numeric_limits<uint64_t>::max)();
}

void StandardShader::ApplyEditorOutlineOverride(PendingInstance& inst) const
{
	if (m_editorOutlineScopeDepth <= 0) return;

	inst.color = m_editorOutlineColor;
	inst.pass = PassType::EditorOutline;
	inst.needsVelocity = false;
	inst.isTrail = false;
	inst.isBright = false;
	inst.skipContactShadowDepthPrepass = true;
	inst.normalTexture = nullptr;
	inst.heightTexture = nullptr;
	inst.metallicRoughnessTexture = nullptr;
	inst.occlusionTexture = nullptr;
	inst.emissiveTexture = nullptr;
	inst.useParallaxOcclusion = false;
	inst.normalMapStrength = 0.0f;
	inst.metallic = 0.0f;
	inst.roughness = 1.0f;
	inst.emissive = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	inst.shadowReceiveStrength = 0.0f;
}

// オーラ用の上書き。
//
// BeginAuraScope 中の DrawModel / DrawMesh を、そのまま専用の additive パスへ回す。
// 元モデルと同じ頂点・同じスキニングを使うので、モデル側の設定を何も変えずに
// 「形に沿った光る縁」だけを追加できる。マテリアルの色・法線・PBRは使わないため、
// 縁の見た目がモデルのマテリアル差で揺れることはない。
void StandardShader::ApplyAuraOverride(PendingInstance& inst) const
{
	if (m_auraScopeDepth <= 0) return;

	const AuraParams& p = m_auraParams;

	inst.pass = PassType::Aura;
	inst.needsVelocity = false;
	inst.isTrail = false;
	// 明るさ抽出は Aura 専用の描画で別に行う。Unlit の BrightMask へ混ぜない。
	inst.isBright = p.bloom;
	inst.skipContactShadowDepthPrepass = true;
	// forceForeground は Aura パスでは「壁越しに見せる」指定として使う。
	// バッチ分けのキーに入っているので、深度あり/なしが同じバッチへ混ざることはない。
	inst.forceForeground = p.throughWall;
	inst.normalTexture = nullptr;
	inst.heightTexture = nullptr;
	inst.metallicRoughnessTexture = nullptr;
	inst.occlusionTexture = nullptr;
	inst.emissiveTexture = nullptr;
	inst.useParallaxOcclusion = false;
	inst.normalMapStrength = 0.0f;
	inst.metallic = 0.0f;
	inst.roughness = 1.0f;
	inst.emissive = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	inst.shadowReceiveStrength = 0.0f;
	// 縁取りは元モデルのアルファ抜きだけを見る。軸フェードや透明指定は持ち込まない。
	inst.axisFade = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
	inst.axisFadeExtra = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);

	inst.aura0 = DirectX::XMFLOAT4(1.0f, (std::max)(p.thickness, 0.0f), (std::max)(p.rimPower, 0.05f), (std::max)(p.intensity, 0.0f));
	inst.aura1 = DirectX::XMFLOAT4(p.color.x, p.color.y, p.color.z, p.timeSeconds);
	inst.aura2 = DirectX::XMFLOAT4(p.pulseHz, std::clamp(p.pulseDepth, 0.0f, 1.0f), p.flowSpeed, p.flowScale);
	inst.aura3 = DirectX::XMFLOAT4(
		(std::max)(p.fadeStartDistance, 0.0f),
		(std::max)(p.fadeEndDistance, 0.0f),
		std::clamp(p.flowStrength, 0.0f, 1.0f),
		std::clamp(p.rimFloor, 0.0f, 1.0f));
}

// ディゾルブ用の上書き。
//
// BeginDissolveScope 中の描画に、画素を抜く閾値と縁の発光を積む。パスは変えない。
// 半透明パスへ回さず clip で抜くので、深度・裏面カリング・遅延G-Bufferはいつもどおりのまま使える。
void StandardShader::ApplyDissolveOverride(PendingInstance& inst) const
{
	if (m_dissolveScopeDepth <= 0) return;
	// Velocity の PS は clip しないので積んでも効かない。オーラと選択枠は本体とは別物なので崩さない。
	if (inst.pass == PassType::Velocity || inst.pass == PassType::Aura || inst.pass == PassType::EditorOutline) return;

	const DissolveParams& p = m_dissolveParams;
	const float amount = std::isfinite(p.amount) ? std::clamp(p.amount, 0.0f, 1.0f) : 0.0f;
	if (amount <= 1.0e-4f) return;

	const float intensity = std::isfinite(p.edgeIntensity) ? (std::max)(p.edgeIntensity, 0.0f) : 0.0f;
	const float direction = (p.sweepDirection > 1.5f) ? 2.0f
		: (p.sweepDirection > 0.5f) ? 1.0f : ((p.sweepDirection < -0.5f) ? -1.0f : 0.0f);
	inst.dissolve0 = DirectX::XMFLOAT4(
		amount,
		std::clamp(p.edgeWidth, 0.0f, 1.0f),
		std::clamp(p.sweepWeight, 0.0f, 1.0f),
		direction);
	inst.dissolve1 = DirectX::XMFLOAT4(
		(std::max)(p.edgeColor.x, 0.0f) * intensity,
		(std::max)(p.edgeColor.y, 0.0f) * intensity,
		(std::max)(p.edgeColor.z, 0.0f) * intensity,
		std::clamp(p.charStrength, 0.0f, 1.0f));
	inst.dissolve2 = DirectX::XMFLOAT4(
		p.sweepLocalMin,
		p.sweepLocalMax,
		(std::max)(p.noiseScale, 1.0e-3f),
		std::isfinite(p.timeSeconds) ? std::fmod(p.timeSeconds, 4096.0f) : 0.0f);

	// 深度プリパスは clip せずに面全体の深度を書くため、抜いた穴から奥の物が見えなくなる。
	// 軸フェードと同じく、崩れている間はプリパスから外して本描画で残した画素だけに深度を書かせる。
	inst.skipContactShadowDepthPrepass = true;
}

// SetDrawOrderHint / SetEarlyDepthOpaqueHint の値をインスタンスへ積む。
// Early-Z の PSO は clip した画素にも深度を書いてしまうので、画素を抜く可能性がある描画には付けない。
// （テクスチャのアルファ抜き・ディゾルブ・軸フェード。透かし（see-through）は後で付くので Batch を作る時にもう一度見る）
void StandardShader::ApplyDrawHints(PendingInstance& inst) const
{
	inst.drawOrderHint = m_currDrawOrderHint;
	inst.earlyDepthOpaque = m_currEarlyDepthOpaque &&
		inst.pass == PassType::LitOpaque &&
		!inst.isTrail && !inst.alphaBlend && !inst.isSkinned && !inst.forceForeground &&
		inst.texture == nullptr &&
		inst.dissolve0.x <= 1.0e-4f &&
		inst.axisFade.x <= 0.5f && inst.axisFadeExtra.y <= 0.5f;
}

namespace
{
	// 透かし（ApplySeeThroughToPending）は Batch を作る直前に軸フェードを付けるので、ここでも確かめる。
	template <class Inst>
	bool UsesEarlyDepthPso(const Inst& inst)
	{
		return inst.earlyDepthOpaque && inst.axisFade.x <= 0.5f && inst.axisFadeExtra.y <= 0.5f;
	}
}

// マテリアルの Bright / 軸フェード / 透明 指定をインスタンスへ反映する。
//
// 透過は「Trailパスへ回して半透明ブレンド」ではなく、
// 不透明パスのままディザ（確率的透過）で画素を間引いて表現する。
//
// Trailパスは深度書き込みOFF・裏面カリングOFFで、トレイルや板ポリ用の設定。
// そこへソリッドなモデルを回すと、自分の裏面や奥にある物が透けて見えて破綻する。
// さらに Lit は遅延シェーディング（G-Buffer）なので、そもそもブレンドできない。
//
// 不透明パスのまま間引けば、深度も裏面カリングも通常どおりのままで、
// Lit / Unlit / Cartoon のどれでも、前方・遅延のどちらでも同じように効く。
// 間引きの粒はこのエンジンの TAA が蓄積で滑らかに均してくれる。
void StandardShader::ApplyMaterialTransparency(
	PendingInstance& inst,
	const Material& material,
	PassType currentPass)
{
	// 影と速度は専用パスなので、見た目に関わる指定は一切効かせない。
	if (currentPass == PassType::Shadow || currentPass == PassType::Velocity)
	{
		inst.axisFade = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
		inst.axisFadeExtra = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		return;
	}

	// Bright は Unlit として普通に描いたうえで、明るさ抽出（ブルーム）にも乗せる。
	if (material.GetShadingModel() == Material::ShadingModel::Bright)
	{
		inst.isBright = true;

		// 明るさ抽出パスは emissive しか出力しない。
		// Emissive が黒のままだと「Brightにしたのに光らない」ので、
		// 指定が無いときはベースカラーを発光色として流用する。
		//
		// 等倍で足すとテクスチャが白飛びして絵柄が消えるため、半分に落とす。
		// もっと強く光らせたい時は Emissive を明示的に指定すれば、そちらが優先される。
		if (inst.emissive.x + inst.emissive.y + inst.emissive.z < 1.0e-4f)
		{
			constexpr float kBrightFallbackScale = 0.5f;
			inst.emissive = DirectX::XMFLOAT3(
				inst.color.x * kBrightFallbackScale,
				inst.color.y * kBrightFallbackScale,
				inst.color.z * kBrightFallbackScale);
		}
	}

	// 軸フェードはマテリアル指定をそのまま積む。モード0なら画素側で素通りする。
	inst.axisFade = DirectX::XMFLOAT4(
		static_cast<float>((std::max)(material.GetAxisFadeMode(), 0)),
		material.GetAxisFadeStart(),
		material.GetAxisFadeEnd(),
		material.GetAxisFadeCurve());

	// y は「透明」指定のフラグ。ONならベース画像のアルファも濃さとして使う。
	inst.axisFadeExtra = DirectX::XMFLOAT4(
		material.GetAxisFadeMinAlpha(),
		material.IsTransparent() ? 1.0f : 0.0f,
		0.0f, 0.0f);

	if (material.IsTransparent())
	{
		// alphaBlend は 0.5 でのカットアウトを飛ばす指定。パスの選択には関わらない。
		// これを立てないと、アルファ0.5未満の画素がディザへ届く前に切り落とされ、
		// 「透明」を入れてもアルファ 0.5〜1.0 の範囲でしか効かなくなる。
		inst.alphaBlend = true;

		// Lit の「透明」（ガラス等）はディザで間引かず、専用の LitGlass パスで実アルファブレンドする。
		// ディザは TAA で均しきれず粒が残るため、ガラスのように薄く広い面では見栄えが悪い。
		// LitGlass は不透明を全部描き終えた後に、深度テストあり・深度書き込みなしで
		// 裏面→表面の順に描くので、箱型のガラスでも奥の面がちゃんと透けて見える。
		// 軸フェードやディゾルブは従来どおりディザのまま（そちらは不透明パスに残す）。
		if (inst.pass == PassType::LitOpaque && material.GetAxisFadeMode() <= 0)
		{
			inst.pass = PassType::LitGlass;
			// y=2 は「ディザせず、アルファをそのまま出力する」印。シェーダー側で見分ける。
			inst.axisFadeExtra.y = 2.0f;
		}
	}

	if (material.IsTransparent() || material.GetAxisFadeMode() > 0)
	{
		// 深度プリパスはディザを掛けずに面全体の深度を書く。
		// 間引いた画素にもその深度が残ると、奥の物が深度テストで弾かれて
		// 隙間から空（先に描いたSkybox）だけが見え、透けていないように見える。
		// 間引く面はプリパスから外し、G-Buffer 本描画で残した画素だけに深度を書かせる。
		inst.skipContactShadowDepthPrepass = true;
	}
}

bool StandardShader::IsCurrentMeshDeformReflectionReceiverOnly() const
{
	if (m_currMeshDeform0.x <= 0.5f)
	{
		return false;
	}

	// Wave/WindAndWave は金属・布・草などにも使えるため、変形しているだけでは
	// DXRの反射対象から外さない。水面マテリアルを明示したときだけ、
	// 自己反射ノイズを避けるために受け面専用として扱う。
	const int mode = static_cast<int>(m_currMeshDeform0.y + 0.5f);
	const bool waterReceiver = (m_currMeshDeform3.x > 0.5f);
	return waterReceiver && (mode == 2 || mode == 3);
}

bool StandardShader::CurrentMeshDeformNeedsVelocity() const
{
	if (m_currMeshDeform0.x <= 0.5f)
	{
		return false;
	}

	const int mode = static_cast<int>(m_currMeshDeform0.y + 0.5f);
	// Wind/Grass は大量の草・葉でVelocityパスを毎フレーム追加すると重くなり、
	// 「一瞬だけ変形してから固まる」原因になりやすい。
	// 水面のWaveだけVelocityを維持し、草/葉は通常描画の頂点シェーダー変形だけにする。
	// mode 5（cmp_GrassField の草専用の風）は例外。草は画面の広い範囲を覆うので、風の動きが
	// モーションベクトルに無いと FSR3 / フレーム生成の履歴に古い位置が残り、残像になる。
	// 草側で近くの区画だけ Velocity を許可し（遠くは PushDrawStateOverride で止める）、量を抑えている。
	return mode == 2 || mode == 5;
}

void StandardShader::ApplyCurrentMeshDeform(PendingInstance& inst) const
{
	inst.forceForeground = (m_foregroundDrawDepth > 0);
	inst.meshDeform0 = m_currMeshDeform0;
	inst.meshDeform1 = m_currMeshDeform1;
	inst.meshDeform2 = m_currMeshDeform2;
	inst.meshDeform3 = DirectX::XMFLOAT4(1.0f, 0.0f, 1.0f, 1.35f);
	inst.meshDeform4 = m_currMeshDeform4;
	inst.meshDeform5 = m_currMeshDeform5;

	bool targetPartMismatch = false;
	if (m_currMeshDeformTargetPartMask != (std::numeric_limits<uint64_t>::max)())
	{
		const int partIndex = inst.partIndex;
		const bool selected =
			(partIndex >= 0 && partIndex < 64) &&
			((m_currMeshDeformTargetPartMask & (uint64_t(1) << static_cast<uint32_t>(partIndex))) != 0);
		targetPartMismatch = !selected;
	}
	else if (m_currMeshDeformTargetPart >= 0)
	{
		targetPartMismatch = (inst.partIndex != m_currMeshDeformTargetPart);
	}
	if (targetPartMismatch)
	{
		inst.meshDeform0 = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		inst.meshDeform1 = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		inst.meshDeform2 = DirectX::XMFLOAT4(1.0f, 1.0f, 0.0f, 0.0f);
		inst.meshDeform4 = DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		inst.meshDeform5 = DirectX::XMFLOAT4(0.0f, 24.0f, 72.0f, 0.035f);
		return;
	}

	if (inst.meshDeform0.x > 0.5f)
	{
		// 風の根元マスクはメッシュごとのAABBから自動で正規化する。
		// これでBlender由来のZ-up植物や、Y-upの草モデルを同じUIで扱える。
		DirectX::XMFLOAT3 bmin{};
		DirectX::XMFLOAT3 bmax{};
		if (TryGetMeshLocalBoundsMinMax(inst.mesh, bmin, bmax))
		{
			const float minVals[3] = { bmin.x, bmin.y, bmin.z };
			const float maxVals[3] = { bmax.x, bmax.y, bmax.z };
			const float extents[3] = {
				(std::max)(0.0f, maxVals[0] - minVals[0]),
				(std::max)(0.0f, maxVals[1] - minVals[1]),
				(std::max)(0.0f, maxVals[2] - minVals[2]) };

			int axis = static_cast<int>(m_currMeshDeformWindMask.x + 0.5f) - 1; // UI: 0=Auto, 1=X, 2=Y, 3=Z
			if (axis < 0 || axis > 2)
			{
				axis = 1;
				if (extents[0] > extents[axis]) axis = 0;
				if (extents[2] > extents[axis]) axis = 2;
			}

			const int anchorMode = static_cast<int>(m_currMeshDeformWindMask.y + 0.5f); // 0=Auto, 1=Min fixed, 2=Max fixed
			float root = minVals[axis];
			if (anchorMode == 2)
			{
				root = maxVals[axis];
			}
			else if (anchorMode == 0)
			{
				// 原点に近い側を根元にする。Blender Z-upの植物は maxZ≈0、通常Y-upは minY≈0 になりやすい。
				root = (std::fabs(minVals[axis]) <= std::fabs(maxVals[axis])) ? minVals[axis] : maxVals[axis];
			}

			const float heightRangeScale = std::clamp(m_currMeshDeformWindMask.w, 0.05f, 10.0f);
			const float invExtent = 1.0f / (std::max)(extents[axis] * heightRangeScale, 1.0e-5f);
			const float curve = std::clamp(m_currMeshDeformWindMask.z, 0.05f, 8.0f);
			inst.meshDeform3 = DirectX::XMFLOAT4(static_cast<float>(axis), root, invExtent, curve);
		}
		else
		{
			const float heightRangeScale = std::clamp(m_currMeshDeformWindMask.w, 0.05f, 10.0f);
			inst.meshDeform3 = DirectX::XMFLOAT4(1.0f, 0.0f, 1.0f / heightRangeScale, std::clamp(m_currMeshDeformWindMask.z, 0.05f, 8.0f));
		}

		inst.needsVelocity = IsCurrentDrawVelocityAllowed() && CurrentMeshDeformNeedsVelocity();
		inst.skipContactShadowDepthPrepass = true;

		// 波で動く受け面は毎フレーム法線が変わるため、DXRの前回結果再利用を止める。
		// 風だけの草・葉には水面用のmaterial maskを付けない。
		const int mode = static_cast<int>(inst.meshDeform0.y + 0.5f);
		if (mode == 2 || mode == 3)
		{
			// Contact Shadow は静的な深度差を前提にしたスクリーンスペース接触影。
			// 波のように頂点が毎フレーム動く面を深度プリパスへ再描画すると、
			// 深度バッファが細かく上書きされ、上面視で白/黒のマダラが出る。
			DxrReflection::InstanceRef().MarkDynamicReceiverThisFrame();

			// 変形水面は自己影が目立ちやすいので通常シャドウ受けだけ外す。
			// Wave / Water のメッシュ分割ECSは、Enable Water Material がOFFでも
			// 海として使われることが多いので、空と釣り合う最低限の水面色補正を自動で入れる。
			inst.shadowReceiveStrength = 0.0f;

			const bool waterMaterialEnabled = (m_currMeshDeform3.x > 0.5f);
			if (!waterMaterialEnabled)
			{
				// 以前は 0.75 の内部マーカーだけで、Lit/GBuffer側の水面色処理に届かなかった。
				// そのためメッシュ分割の海だけ空色とのバランス調整が反映されなかった。
				inst.waterMaterialMask = 1.0f;
				inst.waterOpacity = (std::min)(inst.waterOpacity, 0.78f);
				inst.transmission = (std::max)(inst.transmission, 0.42f);
				inst.waterTintStrength = (std::max)(inst.waterTintStrength, 0.58f);
				inst.roughness = (std::min)(inst.roughness, 0.055f);
				inst.specularStrength = (std::max)(inst.specularStrength, 1.08f);
				inst.clearcoat = (std::max)(inst.clearcoat, 0.34f);
			}
			else
			{
				const float opacity = std::clamp(m_currMeshDeform3.y, 0.05f, 1.0f);
				const float transmission = std::clamp(m_currMeshDeform3.z, 0.0f, 1.0f);
				const float tintStrength = std::clamp(m_currMeshDeform3.w, 0.0f, 1.0f);
				inst.transmission = (std::max)(inst.transmission, transmission);
				inst.waterOpacity = opacity;
				inst.waterTintStrength = (std::max)(tintStrength, 0.52f);
				inst.waterMaterialMask = 1.0f;

				// 太陽反射のキラキラが出るよう、水面として明示した場合だけPBRを水面寄りに補正する。
				// 元マテリアルを完全には潰さず、roughnessは上限だけ下げる。
				const float sparkleIntensity = std::clamp(m_currMeshDeform5.x, 0.0f, 8.0f);
				const float waterRoughnessCap = std::clamp(m_currMeshDeform5.w, 0.005f, 0.25f);
				inst.roughness = (std::min)(inst.roughness, waterRoughnessCap);
				inst.specularStrength = (std::max)(inst.specularStrength, 1.15f + sparkleIntensity * 0.18f);
				inst.clearcoat = (std::max)(inst.clearcoat, 0.45f + std::clamp(sparkleIntensity * 0.07f, 0.0f, 0.35f));

				// 実アルファブレンドは必要なときだけ使う。OFFならDXR反射の受け面としてGBufferに残せる。
				if (m_currMeshDeform3.x > 1.5f && opacity < 0.995f)
				{
					inst.color.w *= opacity;
					inst.isTrail = true;
					inst.pass = ToTransparentPass(inst.pass);
				}
			}
		}
	}
}


bool StandardShader::EnsureSceneFrustumCache()
{
	if (!m_hasSceneViewProjRaw)
		return false;

	if (m_frustumCache.valid && !m_frustumDirty)
		return true;

	using namespace DirectX;
	const XMMATRIX viewM = XMLoadFloat4x4(&m_sceneViewRaw);
	const XMMATRIX projM = XMLoadFloat4x4(&m_sceneProjRaw);
	if (!IsFiniteMatrix(viewM) || !IsFiniteMatrix(projM))
	{
		m_frustumCache.valid = false;
		return false;
	}

	BoundingFrustum::CreateFromMatrix(m_frustumCache.fr, projM);
	XMVECTOR det = XMVectorZero();
	const XMMATRIX invView = XMMatrixInverse(&det, viewM);
	if (!IsFiniteMatrix(invView))
	{
		m_frustumCache.valid = false;
		return false;
	}
	m_frustumCache.fr.Transform(m_frustumCache.fr, invView);

	m_frustumCache.frame = Dx12Device::Instance().GetFrameIndex();
	m_frustumCache.valid = true;
	m_frustumDirty = false;
	return true;
}

bool StandardShader::IsWorldSphereVisibleForPass(const DirectX::XMFLOAT3& worldCenter, float worldRadius, PassType pass)
{
	if (!IsFiniteFloat3(worldCenter) || !std::isfinite(worldRadius))
		return false;
	worldRadius = std::clamp(worldRadius, 0.0f, 1000000.0f);

	if (m_hasSceneCameraCache && IsFiniteFloat3(m_sceneCameraCache.cameraPosition))
	{
		const DirectX::XMFLOAT3 camPos = m_sceneCameraCache.cameraPosition;
		const float dx = worldCenter.x - camPos.x;
		const float dy = worldCenter.y - camPos.y;
		const float dz = worldCenter.z - camPos.z;
		const float distSq = dx * dx + dy * dy + dz * dz;
		if (!std::isfinite(distSq)) return false;

		if (m_drawDistance > 0.0f && pass != PassType::Shadow)
		{
			const float limit = m_drawDistance + worldRadius;
			if (!std::isfinite(limit)) return false;
			if (distSq > limit * limit)
				return false;
		}

		if (pass == PassType::Shadow)
		{
			const float casterD = (m_shadowCasterDistance > 0.0f)
				? m_shadowCasterDistance
				: ((m_shadowDistance > 0.0f) ? m_shadowDistance * 1.5f : 0.0f);
			if (casterD > 0.0f)
			{
				const float limit = casterD + worldRadius;
				if (!std::isfinite(limit)) return false;
				if (distSq > limit * limit)
					return false;
			}
			return true;
		}
	}

	if (!m_hasSceneViewProjRaw || !EnsureSceneFrustumCache())
		return true;

	DirectX::BoundingSphere bs{};
	bs.Center = worldCenter;
	// 画面端の欠けを避けるため、CPU側は少しだけ安全マージンを持たせる。
	bs.Radius = std::clamp(worldRadius + 0.50f, 0.0f, 1000000.0f);
	if (!std::isfinite(bs.Radius)) return false;
	return m_frustumCache.fr.Intersects(bs);
}

bool StandardShader::IsWorldSphereVisible(const DirectX::XMFLOAT3& worldCenter, float worldRadius)
{
	return IsWorldSphereVisibleForPass(worldCenter, worldRadius, m_currentPass);
}

bool StandardShader::IsModelVisible(const ModelData& model, const DirectX::XMMATRIX& world)
{
	if (!IsFiniteMatrix(world))
		return false;
	if (!model.HasBounds())
		return true;

	using namespace DirectX;
	XMVECTOR c = XMLoadFloat3(&model.GetBoundsCenter());
	c = XMVector3TransformCoord(c, world);
	XMFLOAT3 center{};
	XMStoreFloat3(&center, c);
	if (!IsFiniteFloat3(center)) return false;

	const float maxScale = SafeMaxScaleFromWorld(world);
	if (maxScale <= 0.0f || !std::isfinite(maxScale)) return false;
	const float radius = model.GetBoundsRadius() * maxScale;
	if (!std::isfinite(radius)) return false;
	return IsWorldSphereVisibleForPass(center, radius, m_currentPass);
}

bool StandardShader::IsModelVisible(const ModelData& model, const DirectX::XMFLOAT4X4& world)
{
	return IsModelVisible(model, DirectX::XMLoadFloat4x4(&world));
}

bool StandardShader::IsPendingInstanceVisible(const PendingInstance& inst)
{
	if (!IsFiniteFloat4x4(inst.world)) return false;
	if (!IsFiniteFloat4x4(inst.prevWorld)) return false;
	if (!inst.mesh || !inst.mesh->HasBounds())
		return true;

	using namespace DirectX;
	const XMMATRIX world = XMMatrixTranspose(XMLoadFloat4x4(&inst.world));
	if (!IsFiniteMatrix(world)) return false;
	XMVECTOR c = XMLoadFloat3(&inst.mesh->GetBoundsCenter());
	c = XMVector3TransformCoord(c, world);

	XMFLOAT3 center{};
	XMStoreFloat3(&center, c);
	if (!IsFiniteFloat3(center)) return false;

	const float maxScale = SafeMaxScaleFromWorld(world);
	if (maxScale <= 0.0f || !std::isfinite(maxScale)) return false;
	const float baseRadius = inst.mesh->GetBoundsRadius();
	if (!std::isfinite(baseRadius) || baseRadius <= 0.0f) return false;
	// meshDeform0.z はローカル空間の変形振幅。
	// 以前はワールドスケールを掛けていなかったため、大きく拡大した水面/草で
	// 視錐台判定が狭くなり、特定方向で表示/非表示が暴れてGPU待ちになりやすかった。
	const float localDeformMargin = (inst.meshDeform0.x > 0.5f && std::isfinite(inst.meshDeform0.z))
		? std::clamp(std::fabs(inst.meshDeform0.z) * 2.0f, 0.0f, 1024.0f)
		: 0.0f;
	const float radius = (baseRadius + localDeformMargin) * maxScale;
	if (!std::isfinite(radius) || radius <= 0.0f) return false;
	return IsWorldSphereVisibleForPass(center, radius, inst.pass);
}

// プレイヤーが壁の裏などに隠れた時に、手前の物を透かす。
//
// ここでは2つのことをする。
//
// 1. 隠れたかどうかの判定
//    カメラからプレイヤーの足元・胴・頭へ3本のレイを飛ばし、描画されるメッシュの三角形に
//    当たるかを調べる。物理レイだとコライダーを持たない物や、コライダーが見た目とずれている物を
//    見落とすので、見えている形そのもので判定する。結果は RuntimeSeeThrough へ返し、
//    ゲーム側が透かす強さを決める（1フレーム遅れ）。
//
// 2. 透かす物への印付け
//    全メッシュに画素側の判定を掛けるのではなく、カメラからプレイヤーへの線分に
//    境界球が重なるものだけに印（軸フェードのモード6）を付ける。理由は深度プリパス:
//    プリパスはディザを掛けずに面全体の深度を書くので、そこで書かれた壁の深度が残ると、
//    画素を間引いても奥のプレイヤーが深度テストで弾かれて見えない。
//    印を付けたものだけをプリパスから外し、G-Buffer 本描画で残した画素にだけ深度を書かせる
//    （「透明」マテリアルや軸フェードと同じ扱い）。
//
// スキンメッシュ（プレイヤー・敵）と、すでに透明・軸フェードを使っているものは対象外。
// 影・速度のパスは別のインスタンスなので、透けている間も壁の影は落ちる。
void StandardShader::ApplySeeThroughToPending()
{
	RuntimeSeeThrough::Settings s{};
	if (!m_hasSceneCameraCache || !RuntimeSeeThrough::GetRequest(s) ||
		!IsSeeThroughViewCamera(s, m_sceneCameraCache.cameraPosition))
	{
		RuntimeSeeThrough::PublishRenderOccluded(false);
		return;
	}
	const bool markForSeeThrough = s.strength > 0.001f;

	using namespace DirectX;
	const XMVECTOR a = XMLoadFloat3(&m_sceneCameraCache.cameraPosition);
	const XMVECTOR b = XMLoadFloat3(&s.target);
	const XMVECTOR ab = XMVectorSubtract(b, a);
	const float segLen = XMVectorGetX(XMVector3Length(ab));
	if (!std::isfinite(segLen) || segLen < 0.05f)
	{
		RuntimeSeeThrough::PublishRenderOccluded(false);
		return;
	}
	const XMVECTOR dir = XMVectorScale(ab, 1.0f / segLen);

	// 判定用のレイ。s.target は胸の高さ（足元 + 0.9m）なので、足元・胴・頭はそこからのずれで表す。
	static constexpr float kProbeOffsets[3] = { -0.55f, 0.0f, 0.6f };
	// プレイヤーの手前この距離より奥の当たりは、プレイヤーが触れている物なので数えない。
	static constexpr float kProbeEndMargin = 0.3f;
	// 三角形がこれより多いメッシュはレイ判定を省く（地形の大きなメッシュで毎フレーム重くならないように）。
	static constexpr size_t kMaxProbeIndexCount = 3u * 60000u;
	struct Probe { XMVECTOR dir; float length; };
	Probe probes[3]{};
	for (int i = 0; i < 3; ++i)
	{
		const XMVECTOR end = XMVectorAdd(b, XMVectorSet(0.0f, kProbeOffsets[i], 0.0f, 0.0f));
		const XMVECTOR d = XMVectorSubtract(end, a);
		const float len = XMVectorGetX(XMVector3Length(d));
		probes[i].length = len;
		probes[i].dir = (len > 1.0e-4f) ? XMVectorScale(d, 1.0f / len) : dir;
	}
	bool probeBlocked[3] = { false, false, false };
	static const std::vector<XMFLOAT4X4> kNoSkin;

	uint32_t markedCount = 0;
	for (PendingInstance& inst : m_pending)
	{
		if (inst.pass != PassType::LitOpaque &&
			inst.pass != PassType::UnlitOpaque &&
			inst.pass != PassType::CartoonOpaque)
		{
			continue;
		}
		if (inst.isSkinned || inst.isTrail || inst.forceForeground) continue;
		if (inst.axisFade.x > 0.5f || inst.axisFadeExtra.y > 0.5f) continue;
		if (!inst.mesh || !inst.mesh->HasBounds()) continue;
		// 草（mode 5: cmp_GrassField）は足元の低い草なので、プレイヤーを隠す物として数えず、透かしもしない。
		// 透かすとディザの粒が FSR3 の履歴に残ってちらつき・残像になり、区画の三角形へのレイ判定も重い。
		if (inst.meshDeform0.x > 0.5f && static_cast<int>(inst.meshDeform0.y + 0.5f) == 5) continue;

		const XMMATRIX world = XMMatrixTranspose(XMLoadFloat4x4(&inst.world));
		if (!IsFiniteMatrix(world)) continue;
		const XMVECTOR c = XMVector3TransformCoord(XMLoadFloat3(&inst.mesh->GetBoundsCenter()), world);
		const float maxScale = SafeMaxScaleFromWorld(world);
		const float r = inst.mesh->GetBoundsRadius() * maxScale;
		if (!std::isfinite(r) || r <= 0.0f) continue;

		// 全体が床の高さより下にある物（足元の地面）は対象外。
		if (XMVectorGetY(c) + r < s.floorHeight) continue;

		// 線分上の最も近い点との距離。透かす円の半径ぶん太らせた円柱と球の交差を見る。
		const float proj = XMVectorGetX(XMVector3Dot(XMVectorSubtract(c, a), dir));
		if (proj + r < 0.0f) continue;          // カメラより後ろ
		if (proj - r > segLen) continue;        // 全体がプレイヤーより奥
		const float t = std::clamp(proj, 0.0f, segLen);
		const XMVECTOR closest = XMVectorAdd(a, XMVectorScale(dir, t));
		const float dist = XMVectorGetX(XMVector3Length(XMVectorSubtract(c, closest)));
		if (dist > r + s.radius) continue;

		// 隠れたかどうか。境界球がレイの近くにある物だけ、三角形まで調べる。
		if (inst.mesh->HasCpuData() && inst.mesh->GetCpuIndices().size() <= kMaxProbeIndexCount)
		{
			for (int i = 0; i < 3; ++i)
			{
				if (probeBlocked[i]) continue;
				const float pj = XMVectorGetX(XMVector3Dot(XMVectorSubtract(c, a), probes[i].dir));
				if (pj + r < 0.0f || pj - r > probes[i].length) continue;
				const XMVECTOR cp = XMVectorAdd(a, XMVectorScale(probes[i].dir, std::clamp(pj, 0.0f, probes[i].length)));
				if (XMVectorGetX(XMVector3Length(XMVectorSubtract(c, cp))) > r) continue;

				float hitDistance = probes[i].length - kProbeEndMargin;
				if (hitDistance > 0.0f &&
					ModelRaycast::RaycastMesh(*inst.mesh, false, kNoSkin, world, a, probes[i].dir, hitDistance))
				{
					probeBlocked[i] = true;
				}
			}
		}

		if (!markForSeeThrough) continue;
		inst.axisFade = XMFLOAT4(6.0f, 0.0f, 0.0f, 1.0f);
		inst.axisFadeExtra = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		inst.skipContactShadowDepthPrepass = true;
		++markedCount;
	}

	const int blockedCount = (probeBlocked[0] ? 1 : 0) + (probeBlocked[1] ? 1 : 0) + (probeBlocked[2] ? 1 : 0);
	// 胴が遮られているか、3本のうち2本以上が遮られていれば「隠れている」。
	RuntimeSeeThrough::PublishRenderOccluded(probeBlocked[1] || blockedCount >= 2);
	// 自動計測（PROJECT1_BENCH_PROBE=SeeThrough/）用。
	Debug::CpuScopeProfiler::Record("SeeThrough/marked meshes", static_cast<double>(markedCount));
	Debug::CpuScopeProfiler::Record("SeeThrough/render blocked rays", static_cast<double>(blockedCount));
}

// ---------------------------------------------------------------------------
// モデル / メッシュの描画登録 (描画待ち m_pending へ積む共通処理)
// ---------------------------------------------------------------------------

void StandardShader::FillMaterialParams(PendingInstance& inst, const Material& mat)
{
	// テクスチャは呼び出し側で先に決めておく (視差遮蔽の有無が heightTexture に依存するため)。
	inst.useParallaxOcclusion = mat.IsParallaxOcclusionEnabled() && inst.heightTexture != nullptr;
	inst.pomHeightScale = mat.GetParallaxHeightScale();
	inst.pomMinLayers = mat.GetParallaxMinLayers();
	inst.pomMaxLayers = mat.GetParallaxMaxLayers();
	inst.pomMaxTexCoordOffset = mat.GetParallaxMaxTexCoordOffset();
	inst.normalMapStrength = mat.GetNormalMapStrength();
	inst.detailUvScale = mat.GetDetailUvScale();
	inst.detailUvOffset = mat.GetDetailUvOffset();
	inst.detailUvScrollSpeed = mat.GetDetailUvScrollSpeed();
	inst.detailUvMode = mat.GetDetailUvMapMode();
	inst.detailUvClampToEdge = mat.GetDetailUvClampToEdge();
	inst.textureUvScale = mat.GetTextureUvRegionScale();
	inst.textureUvOffset = mat.GetTextureUvRegionOffset();
	inst.textureUvRotationRad = mat.GetTextureUvRotationRadians();
	inst.textureUvFlipX = mat.GetTextureUvFlipX();
	inst.textureUvFlipY = mat.GetTextureUvFlipY();
	inst.textureUvRepeatEnabled = mat.GetTextureUvRepeatEnabled();
	inst.textureUvRepeatX = mat.GetTextureUvRepeatX();
	inst.textureUvRepeatY = mat.GetTextureUvRepeatY();
	inst.baseTextureBrightness = mat.GetBaseTextureBrightness();
	inst.metallic = mat.GetMetallic();
	inst.roughness = mat.GetRoughness();
	inst.emissive = mat.GetEmissive();
	inst.ior = mat.GetIOR();
	inst.specularStrength = mat.GetSpecularStrength();
	inst.aoStrength = mat.GetAOStrength();
	inst.clearcoat = mat.GetClearcoat();
	inst.transmission = mat.GetTransmission();
}

void StandardShader::ApplyBaseTextureBrightness(PendingInstance& inst)
{
	inst.useTexture = (inst.texture && inst.texture->GetSrvGpuHandle().ptr != 0);
	if (!inst.useTexture) return;
	// テクスチャの明るさ倍率は色へ掛けておく (シェーダー側の分岐を増やさないため)。
	constexpr float kMaxBaseTextureBrightness = 16.0f;
	const float brightness = std::clamp(inst.baseTextureBrightness, 0.0f, kMaxBaseTextureBrightness);
	inst.color.x *= brightness;
	inst.color.y *= brightness;
	inst.color.z *= brightness;
}

bool StandardShader::ComputeNeedsVelocity(const PendingInstance& inst)
{
	if (!IsCurrentDrawVelocityAllowed()) return false;
	return inst.isSkinned
		|| std::memcmp(&inst.world, &inst.prevWorld, sizeof(DirectX::XMFLOAT4X4)) != 0
		|| CurrentMeshDeformNeedsVelocity();
}

bool StandardShader::ShouldRegisterDxr()
{
	return IsDxrSceneRegistrationPass(m_currentPass)
		&& IsCurrentDrawDxrRegistrationAllowed()
		&& !IsCurrentMeshDeformReflectionReceiverOnly();
}

template <class RegisterDxr>
void StandardShader::SubmitPendingInstance(PendingInstance& inst, RegisterDxr&& registerDxr)
{
	ApplyCurrentMeshDeform(inst);
	ApplyEditorOutlineOverride(inst);
	ApplyAuraOverride(inst);
	ApplyDissolveOverride(inst);
	ApplyDrawHints(inst);
	if (m_currentPass != PassType::Velocity && inst.needsVelocity)
		m_hasObjectVelocityCandidateThisFrame = true;
	if (!IsPendingInstanceVisible(inst)) return;

	// DXR 登録はカリング後にだけ行う。視点外まで TLAS へ積むと、大量配置で DXR 側が逆に重くなる。
	if (ShouldRegisterDxr())
		registerDxr(static_cast<const PendingInstance&>(inst));

	if (m_pending.size() >= kMaxPendingInstancesPerFrame)
	{
		++m_droppedPendingThisFrame;
		return;
	}
	TrackAnimatedDetailUv(inst);
	m_pending.push_back(inst);
}

size_t StandardShader::ReservePendingForParts(size_t partCount)
{
	if (m_pending.size() >= kMaxPendingInstancesPerFrame) return 0;
	const size_t pushCount = (std::min)(partCount, kMaxPendingInstancesPerFrame - m_pending.size());
	const size_t need = m_pending.size() + pushCount;
	if (need > m_pending.capacity())
		m_pending.reserve(need * 2);
	return pushCount;
}

template <class MeshPartT>
void StandardShader::FillPartMaterial(PendingInstance& inst, const MeshPartT& part, const DirectX::XMFLOAT4& color)
{
	const DirectX::XMFLOAT4 base = part.material.GetBaseColorFactor();
	inst.color = DirectX::XMFLOAT4(base.x * color.x, base.y * color.y, base.z * color.z, base.w * color.w);

	// マテリアル側 (上書き含む) のテクスチャを優先し、無ければ glTF のパーツ側を使う。
	auto pickTexture = [](const Texture* materialTex, const Texture& partTex) -> const Texture*
		{
			if (materialTex) return materialTex;
			return (partTex.GetSrvGpuHandle().ptr != 0) ? &partTex : nullptr;
		};
	inst.texture = pickTexture(part.material.GetBaseColorTexture(), part.texture);
	inst.normalTexture = pickTexture(part.material.GetNormalTexture(), part.normalTexture);
	inst.heightTexture = pickTexture(part.material.GetHeightTexture(), part.heightTexture);
	inst.metallicRoughnessTexture = pickTexture(part.material.GetMetallicRoughnessTexture(), part.metallicRoughnessTexture);
	inst.occlusionTexture = pickTexture(part.material.GetOcclusionTexture(), part.occlusionTexture);
	inst.emissiveTexture = pickTexture(part.material.GetEmissiveTexture(), part.emissiveTexture);
	FillMaterialParams(inst, part.material);
	ApplyBaseTextureBrightness(inst);
	inst.emissive = AddBrightEmissive(inst.emissive);  // 明るさ抽出用のエミッシブ加算を反映する。
}

template <class MeshPartT>
void StandardShader::SubmitModelPart(const MeshPartT& part, int partIndex,
	DirectX::FXMMATRIX world, DirectX::CXMMATRIX prevWorld, const ModelPartDrawParams& params)
{
	using namespace DirectX;
	PendingInstance inst{};
	ApplyCurrentMeshShaderLodSelection(inst);
	inst.mesh = &part.mesh;
	inst.partIndex = partIndex;
	XMStoreFloat4x4(&inst.world, XMMatrixTranspose(world));
	XMStoreFloat4x4(&inst.prevWorld, XMMatrixTranspose(prevWorld));
	if (!IsFiniteFloat4x4(inst.world) || !IsFiniteFloat4x4(inst.prevWorld)) return;

	FillPartMaterial(inst, part, params.color);
	// DXR へはテクスチャ明るさを掛ける前の色を渡す。
	const XMFLOAT4 base = part.material.GetBaseColorFactor();
	const XMFLOAT4 color(base.x * params.color.x, base.y * params.color.y, base.z * params.color.z, base.w * params.color.w);

	inst.isSkinned = part.skinned;
	inst.boneIdx = part.skinned ? params.boneIdx : UINT32_MAX;
	inst.isBright = (m_brightScopeDepth > 0);
	inst.shadowReceiveStrength = m_currShadowReceiveStrength * params.receiveShadowStrength;
	inst.shadowSoftness = m_currShadowSoftness * params.receiveShadowSoftness;
	inst.needsVelocity = ComputeNeedsVelocity(inst);
	if (m_currentPass == PassType::Velocity && !inst.needsVelocity) return;

	inst.pass = (m_currentPass == PassType::Shadow || m_currentPass == PassType::Velocity)
		? m_currentPass
		: ResolvePassForMaterial(part.material, m_mode, false);
	ApplyMaterialTransparency(inst, part.material, m_currentPass);

	SubmitPendingInstance(inst, [&](const PendingInstance&)
		{
			const float metallic = part.material.GetMetallic();
			const float roughness = part.material.GetRoughness();
			if (part.skinned && params.dxrSkinMatrices && !params.dxrSkinMatrices->empty())
			{
				DxrReflection::InstanceRef().RegisterSkinnedInstance(&part.mesh, world, color, metallic, roughness,
					*params.dxrSkinMatrices, SelectDxrBaseColorTexture(part), SelectDxrMetallicRoughnessTexture(part));
			}
			else
			{
				DxrReflection::InstanceRef().RegisterInstance(&part.mesh, world, color, metallic, roughness,
					SelectDxrBaseColorTexture(part), SelectDxrMetallicRoughnessTexture(part));
			}
		});
}


void StandardShader::DrawMesh(
	const Mesh* mesh,
	const DirectX::XMMATRIX& world,
	const DirectX::XMFLOAT4& color,
	const Texture* texture,
	const Texture* normalTexture,
	const Texture* heightTexture,
	const Material* material)
{
	if (!mesh) return;
	if (!IsFiniteMatrix(world) || !IsFiniteFloat4(color)) return;

	PendingInstance inst{};
	ApplyCurrentMeshShaderLodSelection(inst);
	inst.mesh = mesh;
	inst.partIndex = 0;
	// 前回 world は現在 world と同じにする。prevWorld を渡さない呼び出しでもモーションベクトルがノイズにならないように。
	DirectX::XMStoreFloat4x4(&inst.world, DirectX::XMMatrixTranspose(world));
	inst.prevWorld = inst.world;
	if (!IsFiniteFloat4x4(inst.world)) return;

	inst.color = color;
	inst.texture = texture;
	inst.normalTexture = normalTexture ? normalTexture : (material ? material->GetNormalTexture() : nullptr);
	inst.heightTexture = heightTexture ? heightTexture : (material ? material->GetHeightTexture() : nullptr);
	if (material)
	{
		inst.metallicRoughnessTexture = material->GetMetallicRoughnessTexture();
		inst.occlusionTexture = material->GetOcclusionTexture();
		inst.emissiveTexture = material->GetEmissiveTexture();
		FillMaterialParams(inst, *material);
	}
	else
	{
		inst.metallic = 0.0f;
		inst.roughness = 1.0f;
		inst.emissive = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	}
	ApplyBaseTextureBrightness(inst);

	inst.isSkinned = false;
	inst.isBright = (m_brightScopeDepth > 0);
	inst.shadowReceiveStrength = m_currShadowReceiveStrength;
	inst.shadowSoftness = m_currShadowSoftness;
	inst.needsVelocity = ComputeNeedsVelocity(inst);
	if (m_currentPass == PassType::Velocity && !inst.needsVelocity) return;

	inst.pass = (m_currentPass == PassType::Shadow || m_currentPass == PassType::Velocity) ? m_currentPass : ResolvePassForMode(m_mode, false);
	SubmitPendingInstance(inst, [&](const PendingInstance& submitted)
		{
			const Texture* dxrBaseTex = (material && material->GetBaseColorTexture()) ? material->GetBaseColorTexture() : submitted.texture;
			DxrReflection::InstanceRef().RegisterInstance(mesh, world, color, submitted.metallic, submitted.roughness,
				dxrBaseTex, material ? material->GetMetallicRoughnessTexture() : nullptr);
		});
}

void StandardShader::DrawVfxFlipbook(
	const Polygon3D& polygon,
	const DirectX::XMMATRIX& world,
	const DirectX::XMFLOAT4& color,
	const DirectX::XMFLOAT2& uvScale,
	const DirectX::XMFLOAT2& uvOffset,
	bool alphaFromLuminance,
	int effectShaderMode,
	float effectShaderStrength,
	float effectShaderParam0,
	float effectShaderParam1,
	const DirectX::XMFLOAT4& effectShaderColor)
{
	if (m_currentPass == PassType::Shadow || m_currentPass == PassType::Velocity) return;
	if (!IsFiniteMatrix(world) || !IsFiniteFloat4(color)) return;
	if (!std::isfinite(uvScale.x) || !std::isfinite(uvScale.y) ||
		!std::isfinite(uvOffset.x) || !std::isfinite(uvOffset.y)) return;

	const Mesh* mesh = polygon.GetMesh();
	const Texture* tex = polygon.GetTexture();
	if (!mesh || !tex || tex->GetSrvGpuHandle().ptr == 0) return;

	PendingInstance inst{};
	ApplyCurrentMeshShaderLodSelection(inst);
	inst.mesh = mesh;
	inst.partIndex = 0;
	inst.texture = tex;
	inst.color = color;
	inst.textureUvScale = DirectX::XMFLOAT2(
		(std::max)(uvScale.x, 1.0e-6f),
		(std::max)(uvScale.y, 1.0e-6f));
	inst.textureUvOffset = uvOffset;
	inst.useTexture = true;
	inst.alphaFromLuminance = alphaFromLuminance;
	// UnlitTrailでは拡張PBR値を参照しないため、既存ObjectDataのpbrExtra0/1をVFX用に再利用する。
	// ObjectDataGPUのstrideを増やさず、大量描画時のアップロード帯域を維持する。
	// 100を加えた値をVFX専用マーカーとして使い、通常Unlit/TrailのpbrExtra0と区別する。
	inst.ior = 100.0f + static_cast<float>((std::clamp)(effectShaderMode, 0, 5));
	inst.specularStrength = (std::clamp)(effectShaderStrength, 0.0f, 1.0f);
	inst.aoStrength = std::isfinite(effectShaderParam0) ? effectShaderParam0 : 3.0f;
	inst.clearcoat = std::isfinite(effectShaderParam1) ? effectShaderParam1 : 1.0f;
	const DirectX::XMFLOAT4 resolvedEffectColor = IsFiniteFloat4(effectShaderColor)
		? effectShaderColor
		: DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
	inst.transmission = resolvedEffectColor.x;
	inst.waterOpacity = resolvedEffectColor.y;
	inst.waterTintStrength = resolvedEffectColor.z;
	inst.waterMaterialMask = resolvedEffectColor.w;
	inst.isSkinned = false;
	inst.needsVelocity = false;
	inst.metallic = 0.0f;
	inst.roughness = 1.0f;
	inst.emissive = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	inst.shadowReceiveStrength = 0.0f;
	inst.shadowSoftness = 1.0f;
	inst.isTrail = true;
	inst.isBright = false;
	inst.pass = PassType::UnlitTrail;

	DirectX::XMStoreFloat4x4(&inst.world, DirectX::XMMatrixTranspose(world));
	inst.prevWorld = inst.world;
	if (!IsFiniteFloat4x4(inst.world)) return;
	if (!IsPendingInstanceVisible(inst)) return;

	if (m_pending.size() < kMaxPendingInstancesPerFrame)
	{
		m_pending.push_back(inst);
	}
	else
	{
		++m_droppedPendingThisFrame;
	}
}

// ---------------------------------------------------------------------------
// ボーン行列
// ---------------------------------------------------------------------------

uint32_t StandardShader::AllocateBonePalette(const BoneConstantBuffer& bones)
{
	const uint32_t boneIdx = m_activeFrame * kBoneCBPerFrame + m_boneCbCursor;
	// 枠を使い切ったら最後の枠を使い回す (はみ出して他フレームの枠を壊さないため)。
	if (m_boneCbCursor + 1 < kBoneCBPerFrame) ++m_boneCbCursor;
	m_cbBones.Update(bones, boneIdx);
	return boneIdx;
}

uint32_t StandardShader::AcquireBonePalette(const ModelWork& model)
{
	// 同じモデルを Shadow / Lit / Velocity で何度描いても、アップロードはフレーム (Begin) ごとに1回。
	if (auto it = m_bonePalettePerModelWork.find(&model); it != m_bonePalettePerModelWork.end())
		return it->second;

	const auto& bones = model.GetSkinMatrices();
	const auto& prevBones = model.GetPrevSkinMatrices();
	size_t n = bones.size();
	if (n > MaxBones)
	{
		n = MaxBones;
		Debug::Logger::Instance().Warn("StandardShader", "Bone count exceeds MaxBones; truncated.");
	}
	// 前フレームの行列が揃っていない時は、今の行列で代用する (Motion Vector が飛ばないように)。
	const bool hasPrev = !prevBones.empty() && prevBones.size() >= n;

	BoneConstantBuffer boneCB{};
	for (size_t i = 0; i < n; ++i)
	{
		boneCB.bones[i] = bones[i];
		boneCB.bones[MaxBones + i] = hasPrev ? prevBones[i] : bones[i];
	}
	const uint32_t boneIdx = AllocateBonePalette(boneCB);
	m_bonePalettePerModelWork[&model] = boneIdx;
	return boneIdx;
}

uint32_t StandardShader::AcquireBonePalette(const ModelData& model, const ModelDataStaticCache& cache)
{
	using namespace DirectX;
	if (auto it = m_bonePalettePerModelData.find(&model); it != m_bonePalettePerModelData.end())
		return it->second;

	const auto& meshParts = model.GetMeshParts();
	const auto& skins = model.GetSkins();
	auto nodeWorldOr = [](const std::vector<XMMATRIX>& worlds, int index, FXMMATRIX fallback)
		{
			const XMMATRIX m = (index >= 0 && index < (int)worlds.size()) ? worlds[(size_t)index] : fallback;
			return IsFiniteMatrix(m) ? m : fallback;
		};

	BoneConstantBuffer boneCB{};
	size_t dst = 0;
	for (size_t skinIndex = 0; skinIndex < skins.size() && dst < MaxBones; ++skinIndex)
	{
		const XMMATRIX inverseMeshWorld = ResolveInverseSkinnedMeshWorld(static_cast<int>(skinIndex), meshParts, cache.absWorld);
		const XMMATRIX inversePrevMeshWorld = cache.hasPrevAbsWorld
			? ResolveInverseSkinnedMeshWorld(static_cast<int>(skinIndex), meshParts, cache.prevAbsWorld)
			: inverseMeshWorld;

		for (const auto& joint : skins[skinIndex].joints)
		{
			if (dst >= MaxBones)
			{
				Debug::Logger::Instance().Warn("StandardShader", "Bone count exceeds MaxBones; truncated.");
				break;
			}
			const XMMATRIX jointWorld = nodeWorldOr(cache.absWorld, joint.nodeIndex, XMMatrixIdentity());
			XMMATRIX invBind = XMLoadFloat4x4(&joint.inverseBind);
			if (!IsFiniteMatrix(invBind)) invBind = XMMatrixIdentity();

			XMMATRIX finalM = invBind * jointWorld * inverseMeshWorld;
			if (!IsFiniteMatrix(finalM)) finalM = XMMatrixIdentity();
			XMStoreFloat4x4(&boneCB.bones[dst], finalM);

			const XMMATRIX jointWorldPrev = cache.hasPrevAbsWorld
				? nodeWorldOr(cache.prevAbsWorld, joint.nodeIndex, jointWorld)
				: jointWorld;
			XMMATRIX finalPrev = invBind * jointWorldPrev * inversePrevMeshWorld;
			if (!IsFiniteMatrix(finalPrev)) finalPrev = finalM;
			XMStoreFloat4x4(&boneCB.bones[MaxBones + dst], finalPrev);
			++dst;
		}
	}

	const uint32_t boneIdx = AllocateBonePalette(boneCB);
	m_bonePalettePerModelData[&model] = boneIdx;
	return boneIdx;
}

StandardShader::ModelDataStaticCache& StandardShader::UpdateModelDataNodeCache(const ModelData& model)
{
	using namespace DirectX;
	const auto& nodes = model.GetNodes();
	ModelDataStaticCache& sc = m_modelDataStaticCache[&model];
	if (sc.nodeCount != nodes.size())
	{
		sc.nodeCount = nodes.size();
		sc.absWorld.assign(nodes.size(), XMMatrixIdentity());
		sc.prevAbsWorld.assign(nodes.size(), XMMatrixIdentity());
		sc.state.assign(nodes.size(), 0);
		sc.stack.clear();
		sc.lastFrame = 0;
		sc.hasPrevAbsWorld = false;
	}
	// ノードの絶対行列は1フレームに1回だけ計算し、Shadow / Lit / Velocity で共有する。
	if (sc.lastFrame == m_activeFrame) return sc;

	sc.prevAbsWorld = sc.absWorld;
	sc.hasPrevAbsWorld = true;

	// 親を辿って未計算のノードを積み、根元側から順に絶対行列を確定する (state: 0=未, 1=計算中, 2=済)。
	std::fill(sc.state.begin(), sc.state.end(), 0);
	const int n = (int)nodes.size();
	for (int i = 0; i < n; ++i)
	{
		if (sc.state[(size_t)i] == 2) continue;

		int cur = i;
		sc.stack.clear();
		while (cur >= 0 && cur < n && sc.state[(size_t)cur] == 0)
		{
			sc.state[(size_t)cur] = 1;
			sc.stack.push_back(cur);
			cur = nodes[(size_t)cur].parent;
		}

		XMMATRIX parentAbs = (cur >= 0 && cur < n && sc.state[(size_t)cur] == 2) ? sc.absWorld[(size_t)cur] : XMMatrixIdentity();
		for (auto it = sc.stack.rbegin(); it != sc.stack.rend(); ++it)
		{
			const int idx = *it;
			XMMATRIX localM = XMLoadFloat4x4(&nodes[(size_t)idx].world);
			if (!IsFiniteMatrix(localM)) localM = XMMatrixIdentity();
			if (!IsFiniteMatrix(parentAbs)) parentAbs = XMMatrixIdentity();
			XMMATRIX absM = localM * parentAbs;
			if (!IsFiniteMatrix(absM)) absM = XMMatrixIdentity();
			sc.absWorld[(size_t)idx] = absM;
			parentAbs = absM;
			sc.state[(size_t)idx] = 2;
		}
	}
	sc.lastFrame = m_activeFrame;
	return sc;
}

// ---------------------------------------------------------------------------
// DrawModel
// ---------------------------------------------------------------------------

void StandardShader::DrawModel(const ModelWork& model, const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& color)
{
	DrawModel(model, world, world, color);
}

void StandardShader::DrawModel(const ModelWork& model,
	const DirectX::XMFLOAT4X4& world,
	const DirectX::XMFLOAT4X4& prevWorld,
	const DirectX::XMFLOAT4& color)
{
	DrawModel(model, DirectX::XMLoadFloat4x4(&world), DirectX::XMLoadFloat4x4(&prevWorld), color);
}

void StandardShader::DrawModel(const ModelWork& model,
	const DirectX::XMMATRIX& world,
	const DirectX::XMMATRIX& prevWorld,
	const DirectX::XMFLOAT4& color)
{
	using namespace DirectX;
	if (!IsFiniteMatrix(world) || !IsFiniteFloat4(color)) return;
	const XMMATRIX safePrevWorld = IsFiniteMatrix(prevWorld) ? prevWorld : world;

	const auto data = model.GetData();
	if (data && !IsModelVisible(*data, world)) return;

	const auto& parts = model.GetMeshParts();
	const auto& meshWorlds = model.GetMeshWorlds();
	const auto& prevMeshWorlds = model.GetPrevMeshWorlds();
	const size_t pushCount = ReservePendingForParts((std::min)(parts.size(), meshWorlds.size()));
	if (pushCount == 0) return;

	ModelPartDrawParams params{};
	params.color = color;
	if (data)
	{
		params.receiveShadowStrength = data->GetReceiveShadowStrength();
		params.receiveShadowSoftness = data->GetReceiveShadowSoftness();
	}
	if (model.HasSkinnedMesh())
	{
		params.boneIdx = AcquireBonePalette(model);
		params.dxrSkinMatrices = &model.GetSkinMatrices();
	}

	for (size_t i = 0; i < pushCount; ++i)
	{
		const XMMATRIX localW = XMLoadFloat4x4(&meshWorlds[i]);
		if (!IsFiniteMatrix(localW)) continue;
		XMMATRIX localPrevW = XMLoadFloat4x4((i < prevMeshWorlds.size()) ? &prevMeshWorlds[i] : &meshWorlds[i]);
		if (!IsFiniteMatrix(localPrevW)) localPrevW = localW;

		const XMMATRIX finalW = localW * world;
		const XMMATRIX finalPrevW = localPrevW * safePrevWorld;
		if (!IsFiniteMatrix(finalW) || !IsFiniteMatrix(finalPrevW)) continue;
		SubmitModelPart(parts[i], static_cast<int>(i), finalW, finalPrevW, params);
	}
}

void StandardShader::DrawModel(const ModelData& model, const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& color)
{
	DrawModel(model, world, world, color);
}

void StandardShader::DrawModel(const ModelData& model,
	const DirectX::XMMATRIX& world,
	const DirectX::XMMATRIX& prevWorld,
	const DirectX::XMFLOAT4& color)
{
	using namespace DirectX;
	if (!IsFiniteMatrix(world) || !IsFiniteFloat4(color)) return;
	const XMMATRIX safePrevWorld = IsFiniteMatrix(prevWorld) ? prevWorld : world;

	// モデル単位の CPU カリングを先に行い、画面外の大量インスタンスを Mesh Shader / DXR 登録まで進ませない。
	// Velocity パスでも、現在位置が描画範囲外ならここで終わる (prevWorld はモーションベクトル用にだけ使う)。
	if (!IsModelVisible(model, world)) return;

	const auto& meshParts = model.GetMeshParts();
	const size_t pushCount = ReservePendingForParts(meshParts.size());
	if (pushCount == 0) return;

	const ModelDataStaticCache& nodeCache = UpdateModelDataNodeCache(model);
	ModelPartDrawParams params{};
	params.color = color;
	params.receiveShadowStrength = model.GetReceiveShadowStrength();
	params.receiveShadowSoftness = model.GetReceiveShadowSoftness();
	std::vector<XMFLOAT4X4> dxrSkinMatrices;
	if (model.HasSkinnedMesh())
	{
		params.boneIdx = AcquireBonePalette(model, nodeCache);
		// DXR 用のスキン行列は、登録する時だけ作る (Shadow / Velocity パスで毎回作らない)。
		if (ShouldRegisterDxr())
		{
			dxrSkinMatrices = BuildModelDataSkinMatricesForDxr(model, nodeCache.absWorld);
			params.dxrSkinMatrices = &dxrSkinMatrices;
		}
	}

	for (size_t i = 0; i < pushCount; ++i)
	{
		const auto& part = meshParts[i];
		XMMATRIX localW = (part.nodeIndex >= 0 && part.nodeIndex < (int)nodeCache.absWorld.size())
			? nodeCache.absWorld[(size_t)part.nodeIndex]
			: XMMatrixIdentity();
		if (!IsFiniteMatrix(localW)) localW = XMMatrixIdentity();

		const XMMATRIX finalW = localW * world;
		const XMMATRIX finalPrevW = localW * safePrevWorld;
		if (!IsFiniteMatrix(finalW) || !IsFiniteMatrix(finalPrevW)) continue;
		SubmitModelPart(part, static_cast<int>(i), finalW, finalPrevW, params);
	}
}


void StandardShader::DrawPolygon(const Polygon3D& polygon, const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& color)
{
	const Mesh* mesh = polygon.GetMesh();
	const Texture* tex = polygon.GetTexture();

	if (!mesh) return;

	DrawMesh(mesh, world, color, tex);
}

void StandardShader::DrawPolygon(const Polygon3D& polygon,
	const DirectX::XMMATRIX& world,
	const DirectX::XMMATRIX& prevWorld,
	const DirectX::XMFLOAT4& color)
{
	const Mesh* mesh = polygon.GetMesh();
	const Texture* tex = polygon.GetTexture();
	if (!mesh) return;

	const size_t before = m_pending.size();
	DrawMesh(mesh, world, color, tex);

	if (m_pending.size() > before)
	{
		const DirectX::XMMATRIX safePrev = IsFiniteMatrix(prevWorld) ? prevWorld : world;
		DirectX::XMStoreFloat4x4(&m_pending.back().prevWorld, DirectX::XMMatrixTranspose(safePrev));
		if (!IsFiniteFloat4x4(m_pending.back().prevWorld))
		{
			m_pending.back().prevWorld = m_pending.back().world;
		}
	}
}


void StandardShader::DrawPolygonWithVfxEffect(const Polygon3D& polygon,
	const DirectX::XMMATRIX& world,
	const DirectX::XMFLOAT4& color,
	const DirectX::XMFLOAT4& effectParams,
	const DirectX::XMFLOAT4& effectColor)
{
	const Mesh* mesh = polygon.GetMesh();
	const Texture* tex = polygon.GetTexture();
	if (!mesh) return;

	const size_t before = m_pending.size();
	DrawMesh(mesh, world, color, tex);

	// DrawMeshが実際にキューへ積んだ場合だけ、この描画のVFXパラメータを差し替える。
	// Unlitでは拡張PBR値を参照しないため、Trailと同じく既存のpbrExtra0/1枠を再利用する。
	// ObjectDataのstrideを増やさずに済む。
	if (m_pending.size() > before)
	{
		auto& queued = m_pending.back();
		const DirectX::XMFLOAT4 params = IsFiniteFloat4(effectParams)
			? effectParams : DirectX::XMFLOAT4{ 0.0f, 0.0f, 0.0f, 0.0f };
		const DirectX::XMFLOAT4 tint = IsFiniteFloat4(effectColor)
			? effectColor : DirectX::XMFLOAT4{ 1.0f, 1.0f, 1.0f, 1.0f };

		// pbrExtra0 = (ior, specularStrength, aoStrength, clearcoat)
		queued.ior = params.x;
		queued.specularStrength = params.y;
		queued.aoStrength = params.z;
		queued.clearcoat = params.w;
		// pbrExtra1 = (transmission, waterOpacity, waterTintStrength, waterMaterialMask)
		queued.transmission = tint.x;
		queued.waterOpacity = tint.y;
		queued.waterTintStrength = tint.z;
		queued.waterMaterialMask = tint.w;
	}
}

void StandardShader::DrawPolygonTranslucent(const Polygon3D& polygon,
	const DirectX::XMMATRIX& world,
	const DirectX::XMFLOAT4& color)
{
	const Mesh* mesh = polygon.GetMesh();
	const Texture* tex = polygon.GetTexture();
	if (!mesh) return;

	const size_t before = m_pending.size();
	DrawMesh(mesh, world, color, tex);

	// 影・速度のパスではそのまま（呼び出し側で弾く想定）。通常の描画だけ半透明パスへ移す。
	if (m_pending.size() > before && m_currentPass != PassType::Shadow && m_currentPass != PassType::Velocity)
	{
		auto& queued = m_pending.back();
		if (queued.pass == PassType::LitOpaque || queued.pass == PassType::UnlitOpaque ||
			queued.pass == PassType::CartoonOpaque || queued.pass == PassType::EmitOpaque)
		{
			queued.isTrail = true;
			queued.pass = ResolvePassForMode(m_mode, true);
			queued.needsVelocity = false;
			queued.skipContactShadowDepthPrepass = true;
		}
	}
}

void StandardShader::DrawPolygon(const TrailPolygon& trail, const Transform& transform, const DirectX::XMFLOAT4& color)
{
	DrawPolygon(trail, transform.GetMatrix(), color);
}

void StandardShader::DrawPolygon(const TrailPolygon& trail, const DirectX::XMMATRIX& world, const DirectX::XMFLOAT4& color)
{
	const Mesh& meshRef = trail.GetMesh();
	const Texture* tex = trail.GetTexture();

	PendingInstance inst{};
		ApplyCurrentMeshShaderLodSelection(inst);
	inst.mesh = &meshRef;
	inst.partIndex = 0;
	inst.texture = tex;
	inst.color = color;

	DirectX::XMStoreFloat4x4(&inst.world, DirectX::XMMatrixTranspose(world));
	ApplyBaseTextureBrightness(inst);

	inst.isSkinned = false;
	inst.metallic = 0.0f;
	inst.roughness = 1.0f;
	inst.emissive = AddBrightEmissive(DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));  // 明るさ抽出用のエミッシブ加算を反映する。
	inst.isTrail = true;
	inst.shadowReceiveStrength = m_currShadowReceiveStrength;
	inst.shadowSoftness = m_currShadowSoftness;
	inst.isBright = (m_brightScopeDepth > 0);
	inst.pass = ResolvePassForMode(m_mode, true);
	// Trail は DXR の反射に載せない。
	SubmitPendingInstance(inst, [](const PendingInstance&) {});
}

void StandardShader::DrawPolygon(const Polygon3D& polygon, const Transform& transform, const DirectX::XMFLOAT4& color)
{
	DirectX::XMMATRIX world = transform.GetMatrix();
	DrawPolygon(polygon, world, color);
}

namespace
{
	// Mesh Shader の視錐台カリングで、影用カメラの視錐台を広げる量。
	// 平行光は影の caster が範囲の縁にかかりやすいため広め、点光源は近距離なので狭めにしている。
	constexpr float kShadowCullingMargin = 1.5f;
	constexpr float kPointShadowCullingMargin = 0.20f;

	// カメラ空間で、距離 d の断面の四隅を返す (影の範囲計算用)。
	std::array<DirectX::XMVECTOR, 4> MakeFrustumCornersView(float d, float tanHalfFov, float aspect)
	{
		const float h = d * tanHalfFov;
		const float w = h * aspect;
		return {
			DirectX::XMVectorSet(-w, -h, d, 1.0f),
			DirectX::XMVectorSet(-w, +h, d, 1.0f),
			DirectX::XMVectorSet(+w, -h, d, 1.0f),
			DirectX::XMVectorSet(+w, +h, d, 1.0f),
		};
	}

	// 光の向きとほぼ平行にならない up ベクトルを選ぶ (LookAt が退化しないように)。
	DirectX::XMVECTOR ChooseLightUp(DirectX::FXMVECTOR lightDir)
	{
		using namespace DirectX;
		const XMVECTOR up = XMVectorSet(0, 1, 0, 0);
		if (std::fabs(XMVectorGetX(XMVector3Dot(lightDir, up))) > 0.99f)
			return XMVectorSet(0, 0, 1, 0);
		return up;
	}

	// 影の中心を光の right/up 平面上でテクセル単位にスナップする。カメラ移動時の影のちらつきを防ぐ。
	DirectX::XMVECTOR SnapToShadowTexel(DirectX::FXMVECTOR center, DirectX::FXMVECTOR lightDir, DirectX::FXMVECTOR up, float unitsPerTexel)
	{
		using namespace DirectX;
		const XMVECTOR right = XMVector3Normalize(XMVector3Cross(up, lightDir));
		const XMVECTOR planeUp = XMVector3Normalize(XMVector3Cross(lightDir, right));
		const float centerRight = XMVectorGetX(XMVector3Dot(center, right));
		const float centerUp = XMVectorGetX(XMVector3Dot(center, planeUp));
		const float snappedRight = std::floor(centerRight / unitsPerTexel + 0.5f) * unitsPerTexel;
		const float snappedUp = std::floor(centerUp / unitsPerTexel + 0.5f) * unitsPerTexel;
		XMVECTOR result = XMVectorAdd(center, XMVectorScale(right, snappedRight - centerRight));
		return XMVectorAdd(result, XMVectorScale(planeUp, snappedUp - centerUp));
	}
}

// ---------------------------------------------------------------------------
// 描画先・ルート引数の共通処理
// ---------------------------------------------------------------------------

std::pair<UINT, UINT> StandardShader::ResolveViewportSize() const
{
	if (m_outputWidth != 0 && m_outputHeight != 0)
		return { (UINT)m_outputWidth, (UINT)m_outputHeight };
	return { Dx12Device::Instance().GetWidth(), Dx12Device::Instance().GetHeight() };
}

D3D12_CPU_DESCRIPTOR_HANDLE StandardShader::GetSceneOutputRtv() const
{
	return m_hasOutputTargets ? m_outputRtv : Dx12Device::Instance().GetCurrentBackBufferRTV();
}

D3D12_CPU_DESCRIPTOR_HANDLE StandardShader::GetSceneOutputDsv() const
{
	return m_hasOutputTargets ? m_outputDsv : Dx12Device::Instance().GetDepthStencilView();
}

void StandardShader::SetFullViewport(ID3D12GraphicsCommandList* cmd, UINT width, UINT height) const
{
	const D3D12_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
	const D3D12_RECT sc{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
	cmd->RSSetViewports(1, &vp);
	cmd->RSSetScissorRects(1, &sc);
}

void StandardShader::SetSceneViewport(ID3D12GraphicsCommandList* cmd) const
{
	const auto [width, height] = ResolveViewportSize();
	SetFullViewport(cmd, width, height);
}

void StandardShader::BindSceneOutputTargets(ID3D12GraphicsCommandList* cmd) const
{
	const D3D12_CPU_DESCRIPTOR_HANDLE rtv = GetSceneOutputRtv();
	const D3D12_CPU_DESCRIPTOR_HANDLE dsv = GetSceneOutputDsv();
	cmd->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
}

void StandardShader::BindFrameRootResources(ID3D12GraphicsCommandList* cmd, uint32_t cameraCBIndex)
{
	cmd->SetGraphicsRootConstantBufferView(0, m_cbCamera.GetGpuAddress(cameraCBIndex));
	cmd->SetGraphicsRootConstantBufferView(2, m_cbLight.GetGpuAddress(m_activeFrame));
	if (m_objectBuffer[m_activeFrame])
		cmd->SetGraphicsRootShaderResourceView(4, m_objectBuffer[m_activeFrame]->GetGPUVirtualAddress());
}

void StandardShader::BindShadowCamera(ID3D12GraphicsCommandList* cmd,
	DirectX::FXMMATRIX view, DirectX::CXMMATRIX proj, const DirectX::XMFLOAT3& camPos,
	uint32_t cameraSlot, float cullingMargin)
{
	using namespace DirectX;
	CameraConstantBuffer shadowCam{};
	shadowCam.view = XMMatrixTranspose(view);
	shadowCam.projection = XMMatrixTranspose(proj);
	shadowCam.inverseProjection = XMMatrixTranspose(XMMatrixInverse(nullptr, proj));
	shadowCam.cameraPosition = camPos;
	ApplyMeshShaderFrustumCullingConstants(shadowCam, view, proj, cullingMargin);

	const uint32_t camIdx = CameraCBIndex(m_activeFrame, cameraSlot);
	m_cbCamera.Update(shadowCam, camIdx);
	BindFrameRootResources(cmd, camIdx);
}

void StandardShader::RestoreSceneRenderState(ID3D12GraphicsCommandList* cmd)
{
	// 影描画で差し替えたカメラ・ビューポート・描画先を、シーン本編のものへ戻す。
	const uint32_t sceneCamIdx = CameraCBIndex(m_activeFrame, 0);
	m_cbCamera.Update(m_sceneCameraCache, sceneCamIdx);
	BindFrameRootResources(cmd, sceneCamIdx);
	SetSceneViewport(cmd);
	BindSceneOutputTargets(cmd);
}

// ---------------------------------------------------------------------------
// バッチの描画
// ---------------------------------------------------------------------------

void StandardShader::BindBatchForDraw(ID3D12GraphicsCommandList* cmd, const Batch& batch)
{
	UINT drawCB[4] = { batch.baseIndex, 0u, 0u, 0u };
	cmd->SetGraphicsRoot32BitConstants(1, 4, drawCB, 0);

	if (!batch.materialTableCached)
	{
		batch.cachedMaterialTable = GetMaterialTable(batch.texture, batch.normalTexture, batch.heightTexture, batch.metallicRoughnessTexture, batch.occlusionTexture, batch.emissiveTexture);
		batch.materialTableCached = true;
	}
	cmd->SetGraphicsRootDescriptorTable(3, batch.cachedMaterialTable);

	if (batch.isSkinned && batch.boneIdx != UINT32_MAX)
		cmd->SetGraphicsRootConstantBufferView(5, m_cbBones.GetGpuAddress(batch.boneIdx));
}

void StandardShader::DrawBatch(ID3D12GraphicsCommandList* cmd, const Batch& batch)
{
	BindBatchForDraw(cmd, batch);
	batch.mesh->Draw(cmd, batch.instanceNum);
}

bool StandardShader::CanUseMeshShaderForBatch(const Batch& batch, bool psoReady, bool allowBright, const char** rejectReason)
{
	auto reject = [&](const char* reason)
		{
			if (rejectReason) *rejectReason = reason;
			return false;
		};
	if (rejectReason) *rejectReason = "OK";
	if (!m_litShader.IsMeshShaderEnabled()) return reject("disabled in ImGui");
	if (!psoReady) return reject("Mesh Shader PSO is not ready for this pass");
	if (!batch.mesh || !batch.mesh->CanUseMeshShader()) return reject("meshlet buffer is not ready");
	if (batch.isSkinned && batch.boneIdx == UINT32_MAX) return reject("skinned mesh has no bone palette");
	if (batch.isTrail) return reject("trail pass fallback");
	if (batch.isBright && !allowBright) return reject("bright main pass fallback");
	// 揺れ・水面・履歴リセット対象の変形メッシュは、速度/反射/接触影との整合を優先して従来描画に戻す。
	if (batch.forceRegularDraw) return reject("dynamic direct batch: regular indexed draw");
	if (batch.skipContactShadowDepthPrepass) return reject("dynamic/deformed mesh fallback");
	if (!batch.mesh->ShouldUseMeshShader(batch.instanceNum, batch.selectedLod)) return reject("meshlet batch is too small for Mesh Shader");
	return true;
}

template <class ShouldDraw, class BeginRegular, class BeginMesh>
void StandardShader::DrawMeshCapableBatches(ID3D12GraphicsCommandList* cmd, const MeshDrawOptions& options,
	ShouldDraw&& shouldDraw, BeginRegular&& beginRegular, BeginMesh&& beginMesh)
{
	// Mesh Shader 対象と従来描画対象を先に分け、PSO の往復を避ける。
	// static にして毎回のメモリ確保を避ける (描画は1スレッドからしか呼ばれない)。
	static std::vector<const Batch*> depthOnlyBatches;
	static std::vector<const Batch*> alphaClipBatches;
	static std::vector<const Batch*> regularBatches;
	depthOnlyBatches.clear();
	alphaClipBatches.clear();
	regularBatches.clear();
	depthOnlyBatches.reserve(m_batches.size());
	regularBatches.reserve(m_batches.size());

	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0) continue;
		if (!shouldDraw(batch)) continue;

		AddMeshShaderCandidate(options.diagPass);
		AddMeshShaderLodCandidate(options.diagPass, *batch.mesh, batch.instanceNum, batch.selectedLod, batch.forcedLod,
			batch.shadowLodBias, batch.lodSwitchDistance, batch.lodHysteresis, batch.lodSelectionNote);

		const char* rejectReason = "OK";
		if (!CanUseMeshShaderForBatch(batch, options.psoReady, options.allowBright, &rejectReason))
		{
			AddMeshShaderFallback(options.diagPass, rejectReason);
			regularBatches.push_back(&batch);
			continue;
		}

		AddMeshShaderEligible(options.diagPass);
		// Material に alpha mode がないため、base texture を持つ影用 batch は安全側で alpha clip 用 PSO に回す。
		// テクスチャなしの静的メッシュは PS なしの depth-only で描く。
		const bool alphaClip = options.splitShadowAlphaClip && batch.texture && batch.texture->GetSrvGpuHandle().ptr != 0;
		(alphaClip ? alphaClipBatches : depthOnlyBatches).push_back(&batch);
	}

	auto dispatchMeshGroup = [&](const std::vector<const Batch*>& group, bool alphaClip)
		{
			if (group.empty()) return;
#if ENGINECORE_HAS_MESH_SHADER_API
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList6> meshCmd;
			const bool meshCmdOk = SUCCEEDED(cmd->QueryInterface(IID_PPV_ARGS(meshCmd.ReleaseAndGetAddressOf())));
			if (meshCmdOk && beginMesh(cmd, alphaClip))
			{
				for (const Batch* batch : group)
				{
					BindBatchForDraw(cmd, *batch);
					if (batch->mesh->DrawMeshShader(meshCmd.Get(), batch->instanceNum, batch->selectedLod))
					{
						AddMeshShaderDispatchStats(options.diagPass, *batch->mesh, batch->instanceNum, batch->selectedLod);
					}
					else
					{
						AddMeshShaderFallback(options.diagPass, "DispatchMesh call was rejected");
						regularBatches.push_back(batch);
					}
				}
				return;
			}
			const char* reason = !meshCmdOk ? "ID3D12GraphicsCommandList6 is not available"
				: options.beginFailReason ? options.beginFailReason
				: (alphaClip ? "BeginMesh alpha-clip PSO failed" : "BeginMesh depth-only PSO failed");
			AddMeshShaderFallback(options.diagPass, reason);
#else
			AddMeshShaderFallback(options.diagPass, "Mesh Shader API is not available in this build");
#endif
			regularBatches.insert(regularBatches.end(), group.begin(), group.end());
		};
	dispatchMeshGroup(depthOnlyBatches, false);
	dispatchMeshGroup(alphaClipBatches, true);

	if (regularBatches.empty()) return;
	beginRegular(cmd);
	for (const Batch* batch : regularBatches)
		DrawBatch(cmd, *batch);
}

template <class BeginFunc>
void StandardShader::DrawPassBatches(ID3D12GraphicsCommandList* cmd, PassType pass, BeginFunc&& begin)
{
	begin(cmd);
	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0 || batch.pass != pass) continue;
		DrawBatch(cmd, batch);
	}
}

// ---------------------------------------------------------------------------
// End(): 1フレーム分の描画待ちをまとめて GPU へ流す
// ---------------------------------------------------------------------------

void StandardShader::End()
{
	BeginMeshShaderFrameStats();
	ID3D12GraphicsCommandList* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd)
	{
		EmitMeshShaderFrameLog(false);
		return;
	}
#if ENGINECORE_HAS_MESH_SHADER_API
	// Mesh Shader 診断用。同じコマンドリストなら結果は変わらないため、フレームに1回だけ問い合わせる。
	{
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList6> meshCmdProbe;
		m_meshShaderCommandList6AvailableLastFrame =
			SUCCEEDED(cmd->QueryInterface(IID_PPV_ARGS(meshCmdProbe.ReleaseAndGetAddressOf())));
	}
#endif

	cmd->SetGraphicsRootSignature(m_rootSignature.Get());
	cmd->SetGraphicsRootConstantBufferView(0, m_cbCamera.GetGpuAddress(CameraCBIndex(m_activeFrame, 0)));
	cmd->SetGraphicsRootConstantBufferView(2, m_cbLight.GetGpuAddress(m_activeFrame));
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	BindHzbTable(cmd);

	{
		Debug::CpuScope prepareScope("StandardShader::End/sort+pack+upload");
		size_t directBatchCount = 0;
		const size_t directObjectCount = CountDrawableDirectObjects(directBatchCount);
		if (m_pending.empty() && directObjectCount == 0)
		{
			DrawSkybox(cmd);
			EmitMeshShaderFrameLog(false);
			return;
		}
		const UINT packedObjectCount = BuildBatches(directBatchCount);
		if (!UploadObjectData(packedObjectCount)) return;
	}
	cmd->SetGraphicsRootShaderResourceView(4, m_objectBuffer[m_activeFrame]->GetGPUVirtualAddress());

	{
		Debug::CpuScope cpuScope("StandardShader::End/UpdateShadowLight");
		UpdateShadowLightMatrices();
	}
	{
		GpuScopedSection gpuScope(Dx12Device::Instance().GetGpuProfiler(), cmd, "ShadowMap");
		Debug::CpuScope cpuScope("StandardShader::End/RenderShadowMap");
		RenderDirectionalShadowMaps(cmd);
	}
	{
		GpuScopedSection gpuScope(Dx12Device::Instance().GetGpuProfiler(), cmd, "PointShadowCube");
		Debug::CpuScope cpuScope("StandardShader::End/RenderPointShadowMaps");
		RenderPointShadowMaps(cmd);
	}
	{
		// Deferred GBuffer はこの深度を前提に同じ DSV へ書き込む。
		// 省略すると GBuffer/Deferred の深度整合が崩れるため必ず実行する。
		Debug::CpuScope cpuScope("StandardShader::End/ContactShadowDepthPrepass");
		RenderContactShadowDepthPrepass(cmd);
	}
	// 空は深度プリパスの後に描く。物で隠れる画素は深度テストで弾かれ、空の重い計算は見える所だけになる。
	// （プリパスに入らない透明・ディザの面の後ろには、これまでどおり空が描かれる）
	RenderSkyAfterDepthPrepass(cmd);

	Debug::CpuScope mainPassScope("StandardShader::End/GBuffer+forward+trail+aura+bright");
	if (!RenderOpaqueGeometry(cmd))
	{
		// Deferred: 残りはライティング後に RenderForwardAfterDeferred() が描き、後始末もそちらで行う。
		m_deferredGeometryPending = true;
		EmitMeshShaderFrameLog(false);
		return;
	}
	RenderForwardPasses(cmd, ForwardPassMode::AfterOpaque);

	ResetFrameDrawState();
	EmitMeshShaderFrameLog(false);
}

void StandardShader::RenderForwardAfterDeferred()
{
	ID3D12GraphicsCommandList* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd || !m_deferredGeometryPending) return;

	cmd->SetGraphicsRootSignature(m_rootSignature.Get());
	BindFrameRootResources(cmd, CameraCBIndex(m_activeFrame, 0));
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	BindHzbTable(cmd);
	BindSceneOutputTargets(cmd);
	SetSceneViewport(cmd);

	RenderForwardPasses(cmd, ForwardPassMode::AfterDeferredLighting);

	EmitMeshShaderFrameLog(false);
	m_deferredGeometryPending = false;
	ResetFrameDrawState();
}

void StandardShader::ResetFrameDrawState()
{
	m_brightScopeDepth = 0;
	m_editorOutlineScopeDepth = 0;
	m_auraScopeDepth = 0;
	m_dissolveScopeDepth = 0;
	m_brightEmissiveAdd = 0.0f;
	m_currDrawOrderHint = 0;
	m_currEarlyDepthOpaque = false;
	ClearBrightMaskTargets();
	ClearGBufferTargets();
	m_pending.clear();
	m_directBatches.clear();
	m_directObjectData.clear();
}

// ---------------------------------------------------------------------------
// 描画待ち → Batch 化 → GPU アップロード
// ---------------------------------------------------------------------------

bool StandardShader::HasValidDirectObjectRange(const DirectBatch& direct) const
{
	if (!direct.batch.mesh || direct.objectCount == 0) return false;
	return static_cast<size_t>(direct.objectStart) + static_cast<size_t>(direct.objectCount) <= m_directObjectData.size();
}

bool StandardShader::IsDrawableDirectBatch(const DirectBatch& direct) const
{
	// Velocity の direct batch は EndVelocity() が描く。
	return direct.batch.pass != PassType::Velocity && HasValidDirectObjectRange(direct);
}

size_t StandardShader::CountDrawableDirectObjects(size_t& outBatchCount) const
{
	size_t objectCount = 0;
	outBatchCount = 0;
	for (const DirectBatch& direct : m_directBatches)
	{
		if (!IsDrawableDirectBatch(direct)) continue;
		objectCount += direct.objectCount;
		++outBatchCount;
	}
	return objectCount;
}

bool StandardShader::IsSameBatchState(const Batch& b, const PendingInstance& inst)
{
	return b.mesh == inst.mesh &&
		b.texture == inst.texture &&
		b.normalTexture == inst.normalTexture &&
		b.heightTexture == inst.heightTexture &&
		b.metallicRoughnessTexture == inst.metallicRoughnessTexture &&
		b.occlusionTexture == inst.occlusionTexture &&
		b.emissiveTexture == inst.emissiveTexture &&
		b.useParallaxOcclusion == inst.useParallaxOcclusion &&
		b.pomHeightScale == inst.pomHeightScale &&
		b.pomMinLayers == inst.pomMinLayers &&
		b.pomMaxLayers == inst.pomMaxLayers &&
		b.pomMaxTexCoordOffset == inst.pomMaxTexCoordOffset &&
		b.normalMapStrength == inst.normalMapStrength &&
		b.isTrail == inst.isTrail &&
		b.alphaBlend == inst.alphaBlend &&
		b.isBright == inst.isBright &&
		b.skipContactShadowDepthPrepass == inst.skipContactShadowDepthPrepass &&
		b.forceForeground == inst.forceForeground &&
		b.earlyDepthOpaque == UsesEarlyDepthPso(inst) &&
		b.pass == inst.pass &&
		b.selectedLod == inst.selectedLod &&
		b.forcedLod == inst.forcedLod &&
		b.isSkinned == inst.isSkinned && (!inst.isSkinned || b.boneIdx == inst.boneIdx);
}

bool StandardShader::IsSameDirectBatchState(const Batch& a, const Batch& b)
{
	return a.mesh == b.mesh &&
		a.texture == b.texture &&
		a.normalTexture == b.normalTexture &&
		a.heightTexture == b.heightTexture &&
		a.metallicRoughnessTexture == b.metallicRoughnessTexture &&
		a.occlusionTexture == b.occlusionTexture &&
		a.emissiveTexture == b.emissiveTexture &&
		a.useParallaxOcclusion == b.useParallaxOcclusion &&
		a.pomHeightScale == b.pomHeightScale &&
		a.pomMinLayers == b.pomMinLayers &&
		a.pomMaxLayers == b.pomMaxLayers &&
		a.pomMaxTexCoordOffset == b.pomMaxTexCoordOffset &&
		a.normalMapStrength == b.normalMapStrength &&
		a.isTrail == b.isTrail &&
		a.alphaBlend == b.alphaBlend &&
		a.isBright == b.isBright &&
		a.skipContactShadowDepthPrepass == b.skipContactShadowDepthPrepass &&
		a.forceRegularDraw == b.forceRegularDraw &&
		a.forceForeground == b.forceForeground &&
		a.earlyDepthOpaque == b.earlyDepthOpaque &&
		a.pass == b.pass &&
		a.isSkinned == b.isSkinned &&
		a.boneIdx == b.boneIdx &&
		a.selectedLod == b.selectedLod &&
		a.forcedLod == b.forcedLod &&
		a.shadowLodBias == b.shadowLodBias &&
		a.lodSwitchDistance[0] == b.lodSwitchDistance[0] &&
		a.lodSwitchDistance[1] == b.lodSwitchDistance[1] &&
		a.lodSwitchDistance[2] == b.lodSwitchDistance[2] &&
		a.lodHysteresis == b.lodHysteresis;
}

StandardShader::Batch StandardShader::MakeBatchFromInstance(const PendingInstance& inst, UINT baseIndex)
{
	Batch b{};
	b.mesh = inst.mesh;
	b.texture = inst.texture;
	b.normalTexture = inst.normalTexture;
	b.heightTexture = inst.heightTexture;
	b.metallicRoughnessTexture = inst.metallicRoughnessTexture;
	b.occlusionTexture = inst.occlusionTexture;
	b.emissiveTexture = inst.emissiveTexture;
	b.useParallaxOcclusion = inst.useParallaxOcclusion;
	b.pomHeightScale = inst.pomHeightScale;
	b.pomMinLayers = inst.pomMinLayers;
	b.pomMaxLayers = inst.pomMaxLayers;
	b.pomMaxTexCoordOffset = inst.pomMaxTexCoordOffset;
	b.normalMapStrength = inst.normalMapStrength;
	b.baseIndex = baseIndex;
	b.instanceNum = 0;
	b.isTrail = inst.isTrail;
	b.alphaBlend = inst.alphaBlend;
	b.isBright = inst.isBright;
	b.skipContactShadowDepthPrepass = inst.skipContactShadowDepthPrepass;
	b.forceForeground = inst.forceForeground;
	b.forceRegularDraw = inst.forceForeground;
	b.earlyDepthOpaque = UsesEarlyDepthPso(inst);
	b.pass = inst.pass;
	b.isSkinned = inst.isSkinned;
	b.boneIdx = inst.boneIdx;
	b.selectedLod = inst.selectedLod;
	b.forcedLod = inst.forcedLod;
	b.shadowLodBias = inst.shadowLodBias;
	b.lodSwitchDistance[0] = inst.lodSwitchDistance[0];
	b.lodSwitchDistance[1] = inst.lodSwitchDistance[1];
	b.lodSwitchDistance[2] = inst.lodSwitchDistance[2];
	b.lodHysteresis = inst.lodHysteresis;
	b.lodSelectionNote = inst.lodSelectionNote;
	return b;
}

StandardShader::ObjectDataGPU StandardShader::MakeObjectData(const PendingInstance& inst)
{
	ObjectDataGPU obj{};
	obj.world = inst.world;
	obj.color = inst.color;
	obj.emissive = inst.emissive;
	obj.metallic = inst.metallic;
	obj.roughness = inst.roughness;
	obj.pbrExtra0 = DirectX::XMFLOAT4(inst.ior, inst.specularStrength, inst.aoStrength, inst.clearcoat);
	obj.axisFade = inst.axisFade;
	obj.axisFadeExtra = inst.axisFadeExtra;
	obj.aura0 = inst.aura0;
	obj.aura1 = inst.aura1;
	obj.aura2 = inst.aura2;
	obj.aura3 = inst.aura3;
	obj.dissolve0 = inst.dissolve0;
	obj.dissolve1 = inst.dissolve1;
	obj.dissolve2 = inst.dissolve2;
	obj.pbrExtra1 = DirectX::XMFLOAT4(inst.transmission, inst.waterOpacity, inst.waterTintStrength, inst.waterMaterialMask);
	obj.meshDeform0 = inst.meshDeform0;
	obj.meshDeform1 = inst.meshDeform1;
	obj.meshDeform2 = inst.meshDeform2;
	obj.meshDeform3 = inst.meshDeform3;
	obj.meshDeform4 = inst.meshDeform4;
	obj.meshDeform5 = inst.meshDeform5;
	obj.useTexture = inst.useTexture
		? (inst.alphaFromLuminance ? 3u : (inst.isTrail ? 2u : 1u))
		: 0u;
	obj.isSkinned = inst.isSkinned ? 1u : 0u;
	obj.useNormalMap = (inst.normalTexture != nullptr && inst.normalMapStrength > 1.0e-4f) ? 1u : 0u;
	obj.useHeightMap = (inst.useParallaxOcclusion && inst.heightTexture != nullptr && inst.pomHeightScale > 1.0e-5f) ? 1u : 0u;
	obj.pomHeightScale = inst.pomHeightScale;
	obj.pomMinLayers = inst.pomMinLayers;
	obj.pomMaxLayers = inst.pomMaxLayers;
	obj.pomMaxTexCoordOffset = inst.pomMaxTexCoordOffset;
	obj.normalMapStrength = inst.normalMapStrength;
	obj.detailUvMode = inst.detailUvMode;
	obj.detailUvClampToEdge = inst.detailUvClampToEdge ? 1u : 0u;
	obj.textureUvTransform = DirectX::XMFLOAT4(inst.textureUvScale.x, inst.textureUvScale.y, inst.textureUvOffset.x, inst.textureUvOffset.y);
	obj.textureUvFlags = PackTextureUvFlags(inst.textureUvRotationRad, inst.textureUvFlipX, inst.textureUvFlipY, inst.textureUvRepeatEnabled, inst.textureUvRepeatX, inst.textureUvRepeatY);
	obj.detailUvTransform = DirectX::XMFLOAT4(inst.detailUvScale.x, inst.detailUvScale.y, inst.detailUvOffset.x, inst.detailUvOffset.y);
	obj.detailUvAnimation = DirectX::XMFLOAT4(inst.detailUvScrollSpeed.x, inst.detailUvScrollSpeed.y, m_detailTextureTimeSec, 0.0f);
	obj.useMetallicRoughnessMap = (inst.metallicRoughnessTexture != nullptr) ? 1u : 0u;
	obj.useOcclusionMap = (inst.occlusionTexture != nullptr) ? 1u : 0u;
	obj.useEmissiveMap = (inst.emissiveTexture != nullptr) ? 1u : 0u;
	obj.shadowReceiveStrength = inst.shadowReceiveStrength;
	obj.shadowSoftness = inst.shadowSoftness;
	return obj;
}

UINT StandardShader::BuildBatches(size_t directBatchCount)
{
	// 並べ替えとバッチ化の前に印を付ける。印の有無でプリパスに載るかが変わり、別バッチになるため。
	ApplySeeThroughToPending();

	const size_t count = m_pending.size();
	m_batches.clear();
	m_objectData.clear();
	m_batches.reserve(count + directBatchCount);
	// Direct batch のデータは m_directObjectData から直接アップロードするので m_objectData には積まない。
	m_objectData.reserve(count);

	// パス別に、PendingInstance をコピーせずポインタで分類する (大量インスタンス時のコピーを避ける)。
	constexpr int kPassCount = static_cast<int>(PassType::Shadow) + 1;
	static std::vector<const PendingInstance*> sortedPtrs[kPassCount];
	for (auto& list : sortedPtrs)
	{
		list.clear();
		list.reserve((count / kPassCount) + 32);
	}
	for (const PendingInstance& inst : m_pending)
	{
		if (!inst.mesh) continue;
		const int idx = static_cast<int>(inst.pass);
		if (0 <= idx && idx < kPassCount)
			sortedPtrs[idx].push_back(&inst);
	}

	auto isSortable = [](PassType p)
		{
			switch (p)
			{
			case PassType::LitOpaque:
			case PassType::UnlitOpaque:
			case PassType::EmitOpaque:
			case PassType::EditorOutline:
			case PassType::Aura:
			case PassType::Shadow:
				return true;
			default:
				return false;
			}
		};
	// 同じ状態の物が隣り合うように並べ、Batch を大きくする。
	auto instLess = [](const PendingInstance* pa, const PendingInstance* pb)
		{
			const PendingInstance& a = *pa;
			const PendingInstance& b = *pb;
			if (a.isTrail != b.isTrail) return a.isTrail < b.isTrail;
			if (a.isSkinned != b.isSkinned) return a.isSkinned < b.isSkinned;
			if (a.isSkinned && b.isSkinned && a.boneIdx != b.boneIdx) return a.boneIdx < b.boneIdx;
			if (a.isBright != b.isBright) return a.isBright < b.isBright;
			if (a.selectedLod != b.selectedLod) return a.selectedLod < b.selectedLod;
			if (a.texture != b.texture) return a.texture < b.texture;
			if (a.normalTexture != b.normalTexture) return a.normalTexture < b.normalTexture;
			if (a.heightTexture != b.heightTexture) return a.heightTexture < b.heightTexture;
			if (a.metallicRoughnessTexture != b.metallicRoughnessTexture) return a.metallicRoughnessTexture < b.metallicRoughnessTexture;
			if (a.occlusionTexture != b.occlusionTexture) return a.occlusionTexture < b.occlusionTexture;
			if (a.emissiveTexture != b.emissiveTexture) return a.emissiveTexture < b.emissiveTexture;
			// 同じ状態の中では描く順番のヒント（草の区画を手前から）。ヒントなし（0）同士は従来どおり mesh 順。
			if (a.drawOrderHint != b.drawOrderHint) return a.drawOrderHint < b.drawOrderHint;
			return a.mesh < b.mesh;
		};
	// ガラスは半透明の重ね順が見た目に出るので、状態ではなくカメラから遠い順に並べる。
	// world は転置して持っているので、平行移動は _14/_24/_34 にある。
	const DirectX::XMFLOAT3 glassSortEye = m_sceneCameraCache.cameraPosition;
	auto glassFarFirst = [glassSortEye](const PendingInstance* pa, const PendingInstance* pb)
		{
			auto distSq = [&](const PendingInstance& p)
				{
					const float dx = p.world._14 - glassSortEye.x;
					const float dy = p.world._24 - glassSortEye.y;
					const float dz = p.world._34 - glassSortEye.z;
					return dx * dx + dy * dy + dz * dz;
				};
			return distSq(*pa) > distSq(*pb);
		};
	auto sortPass = [&](uint32_t i)
		{
			if (static_cast<PassType>(i) == PassType::LitGlass)
				std::stable_sort(sortedPtrs[i].begin(), sortedPtrs[i].end(), glassFarFirst);
			else if (isSortable(static_cast<PassType>(i)))
				std::sort(sortedPtrs[i].begin(), sortedPtrs[i].end(), instLess);
		};
	// パスごとのリストは互いに独立しているので、インスタンスが多いフレームはパス単位でジョブへ分ける。
	// 比較は m_pending を読むだけなので、並列にソートしても結果は逐次と同じ。
	constexpr size_t kParallelSortMinInstances = 512;
	if (count >= kParallelSortMinInstances)
	{
		JobSystem::Instance().ParallelFor(static_cast<uint32_t>(kPassCount), 1,
			[&](uint32_t begin, uint32_t end)
			{
				for (uint32_t i = begin; i < end; ++i) sortPass(i);
			});
	}
	else
	{
		for (uint32_t i = 0; i < static_cast<uint32_t>(kPassCount); ++i) sortPass(i);
	}

	// 並んだ順に、同じ状態が続く間は1つの Batch へまとめる。
	UINT base = 0;
	for (const auto& list : sortedPtrs)
	{
		Batch cur{};
		bool hasCur = false;
		for (const PendingInstance* inst : list)
		{
			if (!hasCur || !IsSameBatchState(cur, *inst))
			{
				if (hasCur) m_batches.push_back(cur);
				cur = MakeBatchFromInstance(*inst, base);
				hasCur = true;
			}
			m_objectData.push_back(MakeObjectData(*inst));
			++base;
			++cur.instanceNum;
		}
		if (hasCur) m_batches.push_back(cur);
	}

	// 大量配置 fast path。ObjectData は可視 range 順に連続配置し、
	// 同じ mesh/material/LOD の range は1 Draw へ連結する (Chunk culling を細かくしても Draw 数が増えないように)。
	for (const DirectBatch& direct : m_directBatches)
	{
		if (!IsDrawableDirectBatch(direct)) continue;

		Batch b = direct.batch;
		b.baseIndex = base;
		b.instanceNum = direct.objectCount;
		if (!m_batches.empty() &&
			m_batches.back().baseIndex + m_batches.back().instanceNum == b.baseIndex &&
			IsSameDirectBatchState(m_batches.back(), b))
		{
			m_batches.back().instanceNum += b.instanceNum;
		}
		else
		{
			m_batches.push_back(b);
		}
		base += b.instanceNum;
	}
	return base;
}

bool StandardShader::EnsureObjectBufferCapacity(UINT neededSize)
{
	auto& objBuf = m_objectBuffer[m_activeFrame];
	UINT& currSize = m_objectBufferSize[m_activeFrame];
	if (objBuf && currSize >= neededSize) return true;

	constexpr UINT kMinAllocBytes = 64u * sizeof(ObjectDataGPU);
	// カリング状態やEntity追加で必要数が揺れるたびに再確保しないよう、余裕を持たせる。
	constexpr UINT kGrowPaddingBytes = 2u * 1024u * 1024u;
	constexpr UINT kAllocAlignment = 65536u;

	UINT newSize = (currSize == 0) ? (std::max)(neededSize, kMinAllocBytes) : (std::max)(neededSize, currSize * 2);
	if (newSize < UINT_MAX - kGrowPaddingBytes) newSize += kGrowPaddingBytes;
	newSize = (newSize + (kAllocAlignment - 1)) & ~(kAllocAlignment - 1);

	if (objBuf && m_objectMapped[m_activeFrame])
	{
		objBuf->Unmap(0, nullptr);
		m_objectMapped[m_activeFrame] = nullptr;
	}
	if (objBuf)
	{
		// GPU がまだ読んでいる可能性があるため、すぐには解放せず退避しておく。
		m_retiredObjectBuffers[m_activeFrame].push_back(objBuf);
		objBuf.Reset();
	}

	D3D12_HEAP_PROPERTIES heapProps{};
	heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

	D3D12_RESOURCE_DESC resDesc{};
	resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	resDesc.Width = newSize;
	resDesc.Height = 1;
	resDesc.DepthOrArraySize = 1;
	resDesc.MipLevels = 1;
	resDesc.SampleDesc.Count = 1;
	resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

	const HRESULT hr = Dx12Device::Instance().GetDevice()->CreateCommittedResource(
		&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc, D3D12_RESOURCE_STATE_GENERIC_READ,
		nullptr, IID_PPV_ARGS(objBuf.ReleaseAndGetAddressOf()));
	if (FAILED(hr)) return false;

	currSize = newSize;
	return true;
}

bool StandardShader::UploadObjectData(UINT packedObjectCount)
{
	if (!EnsureObjectBufferCapacity(packedObjectCount * static_cast<UINT>(sizeof(ObjectDataGPU)))) return false;

	m_objectDataCountThisFrame[m_activeFrame] = packedObjectCount;
	// 次フレーム以降の再確保を避けるため、reserve の目安を更新する。
	m_reserveHintPending = (std::max)(m_reserveHintPending, m_pending.size());
	m_reserveHintObjectData = (std::max)(m_reserveHintObjectData, m_objectData.size());
	m_reserveHintDirectBatches = (std::max)(m_reserveHintDirectBatches, m_directBatches.size());
	m_reserveHintDirectObjectData = (std::max)(m_reserveHintDirectObjectData, m_directObjectData.size());

	if (!m_objectMapped[m_activeFrame])
	{
		void* mapped = nullptr;
		const D3D12_RANGE noRead{ 0, 0 };
		m_objectBuffer[m_activeFrame]->Map(0, &noRead, &mapped);
		m_objectMapped[m_activeFrame] = mapped;
	}

	// アップロードヒープへ直接パックする (通常: m_objectData、大量配置: m_directObjectData)。
	// direct を一度 m_objectData へ移す二重コピーはしない。
	auto* uploadDst = static_cast<uint8_t*>(m_objectMapped[m_activeFrame]);
	if (!m_objectData.empty())
	{
		std::memcpy(uploadDst, m_objectData.data(), m_objectData.size() * sizeof(ObjectDataGPU));
		uploadDst += m_objectData.size() * sizeof(ObjectDataGPU);
	}
	for (const DirectBatch& direct : m_directBatches)
	{
		if (!IsDrawableDirectBatch(direct)) continue;
		const size_t bytes = static_cast<size_t>(direct.objectCount) * sizeof(ObjectDataGPU);
		std::memcpy(uploadDst, m_directObjectData.data() + direct.objectStart, bytes);
		uploadDst += bytes;
	}
	return true;
}

// ---------------------------------------------------------------------------
// 影行列の計算
// ---------------------------------------------------------------------------

DirectX::XMVECTOR StandardShader::ResolveMainLightDirection() const
{
	using namespace DirectX;
	// 平行光 (range < 0) が先頭にあればその向き、なければ既定の斜め上からの光。
	if (m_lightData.lightCount > 0 && m_lightData.lights[0].range < 0.0f)
	{
		const auto& p = m_lightData.lights[0].position;
		return XMVector3Normalize(XMVectorSet(p.x, p.y, p.z, 0.0f));
	}
	return XMVector3Normalize(XMVectorSet(-0.4f, -0.8f, 0.4f, 0.0f));
}

void StandardShader::UpdateShadowLightMatrices()
{
	using namespace DirectX;

	m_lightData.shadowMapSize = { (float)m_shadowWidth, (float)m_shadowHeight };
	m_lightData.cascadeLambda = m_cascadeLambda;
	m_lightData.cascadeFade = m_cascadeFade;

	const XMVECTOR lightDir = ResolveMainLightDirection();
	if (!m_hasSceneViewProjRaw || !m_hasSceneCameraCache)
	{
		SetFallbackShadowMatrices(lightDir);
		m_cbLight.Update(m_lightData, m_activeFrame);
		return;
	}

	// シーンカメラの射影行列から視錐台のパラメータを取り出す。
	const XMMATRIX camView = XMLoadFloat4x4(&m_sceneViewRaw);
	XMFLOAT4X4 projF = m_sceneProjRaw;
	const float zn = -projF._43 / projF._33;
	const float zf = (projF._33 * zn) / (projF._33 - 1.0f);

	ShadowViewFrustum frustum{};
	frustum.camInvView = XMMatrixInverse(nullptr, camView);
	frustum.tanHalfFov = 1.0f / projF._22;
	frustum.aspect = projF._22 / projF._11;
	frustum.nearDist = (std::max)(0.1f, zn);
	frustum.farDist = (m_shadowDistance > 0.0f) ? (std::min)(m_shadowDistance, zf) : zf;
	if (frustum.farDist <= frustum.nearDist + 0.1f) frustum.farDist = frustum.nearDist + 0.1f;
	m_lightData.shadowDistance = frustum.farDist;

	UpdateCascadeShadowMatrices(lightDir, frustum);
	UpdateExtraDirectionalShadowMatrices(frustum);
	m_cbLight.Update(m_lightData, m_activeFrame);
}

void StandardShader::SetFallbackShadowMatrices(DirectX::FXMVECTOR lightDir)
{
	using namespace DirectX;
	// シーンカメラがまだ無い時は、原点周りの固定範囲を1枚の平行投影で覆う。
	constexpr float kFallbackExtent = 120.0f;
	constexpr float kFallbackLightDistance = 150.0f;
	constexpr float kFallbackNear = 0.1f;
	constexpr float kFallbackFar = 400.0f;

	const XMVECTOR center = XMVectorZero();
	const XMVECTOR lightPos = XMVectorSubtract(center, XMVectorScale(lightDir, kFallbackLightDistance));
	const XMMATRIX lightView = XMMatrixLookAtLH(lightPos, center, ChooseLightUp(lightDir));
	const XMMATRIX lightProj = XMMatrixOrthographicLH(kFallbackExtent, kFallbackExtent, kFallbackNear, kFallbackFar);
	const float texel = kFallbackExtent / (std::max)(1.0f, (float)m_shadowWidth);

	XMFLOAT3 lp{};
	XMStoreFloat3(&lp, lightPos);
	for (int c = 0; c < kCascadeCount; ++c)
	{
		XMStoreFloat4x4(&m_shadowViewRaw[c], lightView);
		XMStoreFloat4x4(&m_shadowProjRaw[c], lightProj);
		m_shadowLightPos[c] = lp;
		XMStoreFloat4x4(&m_lightData.lightViewProj[c], XMMatrixTranspose(lightView * lightProj));
	}
	const float sd = (m_shadowDistance > 0.0f) ? m_shadowDistance : kFallbackFar;
	m_lightData.shadowDistance = sd;
	m_lightData.cascadeSplits = { sd * 0.25f, sd * 0.50f, sd * 0.75f, sd };
	m_lightData.cascadeTexelSize = { texel, texel, texel, texel };
	constexpr float kDepthRange = kFallbackFar - kFallbackNear;
	m_lightData.cascadeDepthRange = { kDepthRange, kDepthRange, kDepthRange, kDepthRange };
}

void StandardShader::UpdateCascadeShadowMatrices(DirectX::FXMVECTOR lightDir, const ShadowViewFrustum& frustum)
{
	using namespace DirectX;
	const float shadowNear = frustum.nearDist;
	const float shadowFar = frustum.farDist;

	// 対数分割と均等分割を cascadeLambda で混ぜる (PSSM)。
	float splits[kCascadeCount] = {};
	for (int i = 1; i <= kCascadeCount; ++i)
	{
		const float p = (float)i / (float)kCascadeCount;
		const float logd = shadowNear * std::pow(shadowFar / shadowNear, p);
		const float unid = shadowNear + (shadowFar - shadowNear) * p;
		splits[i - 1] = unid + (logd - unid) * m_cascadeLambda;
	}
	m_lightData.cascadeSplits = { splits[0], splits[1], splits[2], splits[3] };

	float cascadeTexelWorld[kCascadeCount] = {};
	// カスケードごとの平行投影の深度レンジ。正規化深度で指定された shadowBias をワールド量へ戻すのに使う。
	float cascadeDepthWorld[kCascadeCount] = {};

	const XMVECTOR up = ChooseLightUp(lightDir);
	// CSM は受け手 (カメラ視錐台) 基準だが、影を落とす物は視錐台の外 (特に低い太陽の上流) にもある。
	// その分だけ光のカメラを後ろへ引き、上流の caster が near 面の後ろへ落ちないようにする。
	const float configuredCasterDistance =
		(m_shadowCasterDistance > 0.0f)
		? m_shadowCasterDistance
		: ((m_shadowDistance > 0.0f) ? m_shadowDistance * 1.5f : shadowFar);
	const float casterSearchDistance = std::clamp(
		(configuredCasterDistance > 0.0f) ? configuredCasterDistance : shadowFar, 80.0f, 800.0f);

	for (int c = 0; c < kCascadeCount; ++c)
	{
		const float nearD = (c == 0) ? shadowNear : splits[c - 1];
		const float farD = splits[c];
		const auto nearC = MakeFrustumCornersView(nearD, frustum.tanHalfFov, frustum.aspect);
		const auto farC = MakeFrustumCornersView(farD, frustum.tanHalfFov, frustum.aspect);

		std::array<XMVECTOR, 8> cornersWorld{};
		for (int i = 0; i < 4; ++i)
		{
			cornersWorld[i] = XMVector3TransformCoord(nearC[i], frustum.camInvView);
			cornersWorld[i + 4] = XMVector3TransformCoord(farC[i], frustum.camInvView);
		}
		XMVECTOR center = XMVectorZero();
		for (const XMVECTOR& v : cornersWorld) center += v;
		center /= 8.0f;

		// XY は回転しても大きさが変わらない外接球で決める (AABB だとカメラ回転で遠景の影が泳ぐ)。
		float radius = 0.0f;
		for (const XMVECTOR& v : cornersWorld)
			radius = (std::max)(radius, XMVectorGetX(XMVector3Length(XMVectorSubtract(v, center))));
		const float marginXY = (c <= 1) ? 2.5f : 4.0f;
		radius = (std::max)(radius + marginXY, 0.5f);
		// FOV の微小な揺れで毎フレーム投影サイズが変わらないよう量子化する。
		radius = std::ceil(radius * 16.0f) / 16.0f;
		const float unitsPerTexel = (std::max)(radius * 2.0f / (float)m_shadowWidth, 1.0e-6f);
		center = SnapToShadowTexel(center, lightDir, up, unitsPerTexel);

		const float lightDist = radius * 2.0f + casterSearchDistance + 50.0f;
		const XMVECTOR lightPos = XMVectorSubtract(center, XMVectorScale(lightDir, lightDist));
		const XMMATRIX lightView = XMMatrixLookAtLH(lightPos, center, up);

		float minZ = (std::numeric_limits<float>::max)();
		float maxZ = -(std::numeric_limits<float>::max)();
		for (const XMVECTOR& v : cornersWorld)
		{
			const float z = XMVectorGetZ(XMVector3TransformCoord(v, lightView));
			minZ = (std::min)(minZ, z);
			maxZ = (std::max)(maxZ, z);
		}
		constexpr float kReceiverMarginZ = 16.0f;
		// 上流の caster の押し出し分を丸ごと深度レンジに含める。
		// 以前の固定 55 では、低い太陽やカメラ回転で caster が視錐台外にある時に長い影が欠けた。
		const float casterMarginZ = (std::max)(casterSearchDistance, (std::max)(0.0f, farD - nearD) * 2.5f);
		minZ -= kReceiverMarginZ + casterMarginZ;
		maxZ += kReceiverMarginZ + 8.0f;
		if (maxZ <= minZ + 0.01f) maxZ = minZ + 0.01f;

		cascadeTexelWorld[c] = unitsPerTexel;
		cascadeDepthWorld[c] = (std::max)(maxZ - minZ, 0.01f);
		const XMMATRIX lightProj = XMMatrixOrthographicOffCenterLH(-radius, radius, -radius, radius, minZ, maxZ);

		XMStoreFloat4x4(&m_shadowViewRaw[c], lightView);
		XMStoreFloat4x4(&m_shadowProjRaw[c], lightProj);
		XMStoreFloat3(&m_shadowLightPos[c], lightPos);
		XMStoreFloat4x4(&m_lightData.lightViewProj[c], XMMatrixTranspose(lightView * lightProj));
	}

	m_lightData.cascadeTexelSize = { cascadeTexelWorld[0], cascadeTexelWorld[1], cascadeTexelWorld[2], cascadeTexelWorld[3] };
	m_lightData.cascadeDepthRange = { cascadeDepthWorld[0], cascadeDepthWorld[1], cascadeDepthWorld[2], cascadeDepthWorld[3] };
}

void StandardShader::UpdateExtraDirectionalShadowMatrices(const ShadowViewFrustum& frustum)
{
	using namespace DirectX;
	// 追加平行光はカスケード分割せず、shadowNear～shadowFar 全体を1枚の平行投影で覆う。
	const auto nearAll = MakeFrustumCornersView(frustum.nearDist, frustum.tanHalfFov, frustum.aspect);
	const auto farAll = MakeFrustumCornersView(frustum.farDist, frustum.tanHalfFov, frustum.aspect);
	std::array<XMVECTOR, 8> cornersWorld{};
	for (int i = 0; i < 4; ++i)
	{
		cornersWorld[i] = XMVector3TransformCoord(nearAll[i], frustum.camInvView);
		cornersWorld[i + 4] = XMVector3TransformCoord(farAll[i], frustum.camInvView);
	}
	XMVECTOR focusCenter = XMVectorZero();
	for (const XMVECTOR& v : cornersWorld) focusCenter += v;
	focusCenter /= 8.0f;

	float focusRadius = 0.0f;
	for (const XMVECTOR& v : cornersWorld)
		focusRadius = (std::max)(focusRadius, XMVectorGetX(XMVector3Length(XMVectorSubtract(v, focusCenter))));
	focusRadius = std::ceil(((std::max)(focusRadius, 0.5f) + 4.0f) * 16.0f) / 16.0f;

	const float extraCasterDistance = std::clamp(
		(m_shadowCasterDistance > 0.0f) ? m_shadowCasterDistance : frustum.farDist * 1.5f, 80.0f, 800.0f);
	const float unitsPerTexel = (std::max)(focusRadius * 2.0f / (float)m_shadowWidth, 1.0e-6f);

	for (int li = 1; li < m_lightData.lightCount && li < kMaxLights; ++li)
	{
		const PointLight& extra = m_lightData.lights[li];
		// Point/Spot はキューブ影を使うのでここでは扱わない。
		if (extra.range >= 0.0f) continue;
		const int slot = extra.shadowMapIndex;
		if (slot < 0 || slot >= kMaxExtraDirectionalShadows) continue;

		XMVECTOR dir = XMVectorSet(extra.position.x, extra.position.y, extra.position.z, 0.0f);
		if (XMVectorGetX(XMVector3LengthSq(dir)) < 1.0e-8f)
			dir = XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f);
		dir = XMVector3Normalize(dir);
		const XMVECTOR up = ChooseLightUp(dir);
		const XMVECTOR center = SnapToShadowTexel(focusCenter, dir, up, unitsPerTexel);

		const float lightDist = focusRadius * 2.0f + extraCasterDistance + 50.0f;
		const XMVECTOR lightPos = XMVectorSubtract(center, XMVectorScale(dir, lightDist));
		const XMMATRIX view = XMMatrixLookAtLH(lightPos, center, up);
		const XMMATRIX proj = XMMatrixOrthographicOffCenterLH(
			-focusRadius, focusRadius, -focusRadius, focusRadius,
			1.0f, lightDist + focusRadius * 2.0f + extraCasterDistance);

		XMStoreFloat4x4(&m_extraDirShadowViewRaw[slot], view);
		XMStoreFloat4x4(&m_extraDirShadowProjRaw[slot], proj);
		XMStoreFloat3(&m_extraDirShadowLightPos[slot], lightPos);
		XMStoreFloat4x4(&m_lightData.extraDirectionalViewProj[slot], XMMatrixTranspose(view * proj));
	}
	m_lightData.extraDirectionalShadowParams.y = unitsPerTexel;
}

// ---------------------------------------------------------------------------
// 影マップ・深度プリパス・空
// ---------------------------------------------------------------------------

void StandardShader::DrawShadowCasters(ID3D12GraphicsCommandList* cmd)
{
	const MeshDrawOptions options{ MeshShaderPass::Shadow, m_shadowShader.CanUseMeshShader(), true, true };
	DrawMeshCapableBatches(cmd, options,
		[](const Batch& batch) { return batch.pass == PassType::Shadow; },
		[this](auto* c) { m_shadowShader.Begin(c); },
		[this](auto* c, bool alphaClip) { return m_shadowShader.BeginMesh(c, alphaClip); });
}

void StandardShader::UpdateCascadeShadowDiagnostics()
{
	auto& diag = m_shadowMeshShaderDiagnostics;
	diag.usesLightFrustumCulling = true;
	diag.cascadeMatricesUpdated = true;
	diag.cascadeSplits[0] = m_lightData.cascadeSplits.x;
	diag.cascadeSplits[1] = m_lightData.cascadeSplits.y;
	diag.cascadeSplits[2] = m_lightData.cascadeSplits.z;
	diag.cascadeSplits[3] = m_lightData.cascadeSplits.w;
	diag.cascadeTexelSize[0] = m_lightData.cascadeTexelSize.x;
	diag.cascadeTexelSize[1] = m_lightData.cascadeTexelSize.y;
	diag.cascadeTexelSize[2] = m_lightData.cascadeTexelSize.z;
	diag.cascadeTexelSize[3] = m_lightData.cascadeTexelSize.w;

	// 影の caster はカスケードごとに選別していないため、全カスケード同じ値になる。1回だけ数える。
	uint32_t instances = 0;
	uint64_t meshlets = 0;
	uint64_t triangles = 0;
	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0 || batch.pass != PassType::Shadow) continue;
		instances += batch.instanceNum;
		meshlets += static_cast<uint64_t>(batch.mesh->GetMeshletCount()) * batch.instanceNum;
		triangles += static_cast<uint64_t>(batch.mesh->GetIndexCount() / 3u) * batch.instanceNum;
	}
	for (int c = 0; c < kCascadeCount; ++c)
	{
		diag.cascadeDrawCount[c] = instances;
		diag.cascadeMeshletGroups[c] = meshlets;
		diag.cascadeTriangles[c] = triangles;
	}
	diag.lastStatus = "Shadow uses cascade light-view frustum planes for meshlet culling";
}

void StandardShader::RenderDirectionalShadowMaps(ID3D12GraphicsCommandList* cmd)
{
	using namespace DirectX;
	if (!m_shadowMap || m_shadowSrvIndex == UINT32_MAX) return;

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	BindHzbTable(cmd);
	TransitionResource(cmd, m_shadowMap.Get(), m_shadowMapState, D3D12_RESOURCE_STATE_DEPTH_WRITE);
	SetFullViewport(cmd, static_cast<UINT>(m_shadowWidth), static_cast<UINT>(m_shadowHeight));
	UpdateCascadeShadowDiagnostics();

	for (int c = 0; c < kCascadeCount; ++c)
	{
		BindShadowCamera(cmd, XMLoadFloat4x4(&m_shadowViewRaw[c]), XMLoadFloat4x4(&m_shadowProjRaw[c]),
			m_shadowLightPos[c], 1u + static_cast<uint32_t>(c), kShadowCullingMargin);

		const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_shadowDsv[c];
		cmd->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
		cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
		DrawShadowCasters(cmd);
	}

	// 追加平行光の影。カスケードの後ろのスライスへ1本につき1枚描く。
	for (int e = 0; e < kMaxExtraDirectionalShadows; ++e)
	{
		const bool active = e < m_extraDirShadowCount;
		// 使わない枠は、直前まで使っていた場合だけ1回クリアして前フレームの深度を捨てる。
		// 追加平行光のないシーンで 4096x4096 のクリアを毎フレーム払わない。
		if (!active && !m_extraDirShadowSliceUsed[e]) continue;

		const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_shadowDsv[kCascadeCount + e];
		cmd->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
		cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
		m_extraDirShadowSliceUsed[e] = active;
		if (!active) continue;

		// Camera CB の追加平行光用スロットは、Cascade/Point 枠の後ろに置く。
		const uint32_t cameraSlot = 1u + static_cast<uint32_t>(kCascadeCount)
			+ static_cast<uint32_t>(kMaxPointShadowLights * kPointShadowFaceCount) + static_cast<uint32_t>(e);
		BindShadowCamera(cmd, XMLoadFloat4x4(&m_extraDirShadowViewRaw[e]), XMLoadFloat4x4(&m_extraDirShadowProjRaw[e]),
			m_extraDirShadowLightPos[e], cameraSlot, kShadowCullingMargin);
		DrawShadowCasters(cmd);
	}

	TransitionResource(cmd, m_shadowMap.Get(), m_shadowMapState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	RestoreSceneRenderState(cmd);
}

void StandardShader::RenderPointShadowMaps(ID3D12GraphicsCommandList* cmd)
{
	using namespace DirectX;
	if (!m_pointShadowMap || m_pointShadowSrvIndex == UINT32_MAX) return;
	const int activeCount = std::clamp(static_cast<int>(m_lightData.pointShadowParams.z + 0.5f), 0, kMaxPointShadowLights);
	if (activeCount <= 0) return;

	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	BindHzbTable(cmd);
	TransitionResource(cmd, m_pointShadowMap.Get(), m_pointShadowMapState, D3D12_RESOURCE_STATE_DEPTH_WRITE);
	SetFullViewport(cmd, static_cast<UINT>(m_pointShadowSize), static_cast<UINT>(m_pointShadowSize));

	// キューブの6面 (+X, -X, +Y, -Y, +Z, -Z) の向きと up。
	const XMVECTOR dirs[kPointShadowFaceCount] = {
		XMVectorSet( 1, 0, 0, 0), XMVectorSet(-1, 0, 0, 0),
		XMVectorSet( 0, 1, 0, 0), XMVectorSet( 0,-1, 0, 0),
		XMVectorSet( 0, 0, 1, 0), XMVectorSet( 0, 0,-1, 0) };
	const XMVECTOR ups[kPointShadowFaceCount] = {
		XMVectorSet(0,1,0,0), XMVectorSet(0,1,0,0),
		XMVectorSet(0,0,-1,0), XMVectorSet(0,0,1,0),
		XMVectorSet(0,1,0,0), XMVectorSet(0,1,0,0) };
	// Point/Spot の影は bias なしの深度 PSO を使う。受け手側でワールド空間の法線/テクセル bias を掛けるため、
	// 平行光用のラスタ bias も掛けると二重になり、影がモデルから浮いて見える。
	const MeshDrawOptions options{ MeshShaderPass::Shadow, m_shadowShader.CanUseMeshShader(), true, true };

	for (int lightSlot = 1; lightSlot < m_lightData.lightCount; ++lightSlot)
	{
		const PointLight& light = m_lightData.lights[lightSlot];
		if (light.range <= 0.0f || light.shadowMapIndex < 0 || light.shadowMapIndex >= activeCount) continue;
		const XMVECTOR eye = XMVectorSet(light.position.x, light.position.y, light.position.z, 1.0f);
		const float nearPlane = std::clamp(light.shadowNear, 0.01f, (std::max)(0.02f, light.range * 0.25f));
		const float farPlane = (std::max)(nearPlane + 0.05f, light.range);
		const XMMATRIX proj = XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, nearPlane, farPlane);

		for (int face = 0; face < kPointShadowFaceCount; ++face)
		{
			const int slice = light.shadowMapIndex * kPointShadowFaceCount + face;
			const XMMATRIX view = XMMatrixLookAtLH(eye, XMVectorAdd(eye, dirs[face]), ups[face]);
			BindShadowCamera(cmd, view, proj, light.position, 1u + kCascadeCount + static_cast<uint32_t>(slice), kPointShadowCullingMargin);

			const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_pointShadowDsv[slice];
			cmd->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
			cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
			DrawMeshCapableBatches(cmd, options,
				[](const Batch& batch) { return batch.pass == PassType::Shadow; },
				[this](auto* c) { m_shadowShader.BeginSceneDepth(c); },
				[this](auto* c, bool alphaClip) { return m_shadowShader.BeginMeshSceneDepth(c, alphaClip); });
		}
	}

	TransitionResource(cmd, m_pointShadowMap.Get(), m_pointShadowMapState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	RestoreSceneRenderState(cmd);
}

void StandardShader::RenderContactShadowDepthPrepass(ID3D12GraphicsCommandList* cmd)
{
	if (!m_hasGBufferTargets || !m_deferredGeometryPass) return;
	if (m_lightData.shadowContactParams.x < 0.5f) return;
	const D3D12_CPU_DESCRIPTOR_HANDLE outDsv = GetSceneOutputDsv();
	if (outDsv.ptr == 0) return;

	GpuScopedSection gpuScope(Dx12Device::Instance().GetGpuProfiler(), cmd, "ContactShadowDepthPrepass");
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSignature.Get());
	BindHzbTable(cmd);
	BindFrameRootResources(cmd, CameraCBIndex(m_activeFrame, 0));
	SetSceneViewport(cmd);
	cmd->OMSetRenderTargets(0, nullptr, FALSE, &outDsv);

	// Contact Shadow / alpha clip / Direct Batch を含む、不透明な scene depth だけを先に確定する。
	auto writesSceneDepth = [](const Batch& batch)
		{
			switch (batch.pass)
			{
			case PassType::LitTrail:
			case PassType::LitGlass:
			case PassType::UnlitTrail:
			case PassType::EmitOpaque:
			case PassType::EmitTrail:
			case PassType::CartoonTrail:
			case PassType::EditorOutline:
			case PassType::Aura:
			case PassType::Velocity:
			case PassType::Shadow:
				return false;
			default:
				return !batch.skipContactShadowDepthPrepass;
			}
		};
	const MeshDrawOptions options{ MeshShaderPass::ContactDepth, m_shadowShader.CanUseMeshShader(), true, true };
	DrawMeshCapableBatches(cmd, options, writesSceneDepth,
		[this](auto* c) { m_shadowShader.BeginSceneDepth(c); },
		[this](auto* c, bool alphaClip) { return m_shadowShader.BeginMeshSceneDepth(c, alphaClip); });
}

void StandardShader::RenderSkyAfterDepthPrepass(ID3D12GraphicsCommandList* cmd)
{
	GpuScopedSection gpuScope(Dx12Device::Instance().GetGpuProfiler(), cmd, "SkyboxIBL");
	BindSceneOutputTargets(cmd);
	SetSceneViewport(cmd);
	DrawSkybox(cmd);
}

// ---------------------------------------------------------------------------
// 本編パス
// ---------------------------------------------------------------------------

bool StandardShader::RenderOpaqueGeometry(ID3D12GraphicsCommandList* cmd)
{
	const MeshDrawOptions litOptions{ MeshShaderPass::Lit, m_litShader.CanUseMeshShader(), false, false };
	// Early-Z 専用の物（草など clip しない不透明物）は、ほかの不透明物を全部描いてから描く。
	// 先に書かれた深度で隠れた画素は [earlydepthstencil] の PSO がピクセルシェーダーの前に捨てる。
	auto isLitOpaque = [](const Batch& batch) { return batch.pass == PassType::LitOpaque && !batch.earlyDepthOpaque; };
	auto isLitOpaqueEarlyDepth = [](const Batch& batch) { return batch.pass == PassType::LitOpaque && batch.earlyDepthOpaque; };
	// Early-Z の物は動的・変形メッシュなので Mesh Shader の対象外（来ても通常描画へ回す）。
	auto noMeshPso = [](auto*, bool) { return false; };

	if (!m_hasGBufferTargets)
	{
		DrawMeshCapableBatches(cmd, litOptions, isLitOpaque,
			[this](auto* c) { m_litShader.Begin(c); },
			[this](auto* c, bool) { return m_litShader.BeginMesh(c); });
		DrawMeshCapableBatches(cmd, litOptions, isLitOpaqueEarlyDepth,
			[this](auto* c) { m_litShader.BeginEarlyDepth(c); }, noMeshPso);
		return true;
	}

	const D3D12_CPU_DESCRIPTOR_HANDLE outRtv = GetSceneOutputRtv();
	const D3D12_CPU_DESCRIPTOR_HANDLE outDsv = GetSceneOutputDsv();
	if (m_deferredGeometryPass)
	{
		// Deferred: GBuffer だけを書き、ライティングは後段に任せる。
		const D3D12_CPU_DESCRIPTOR_HANDLE gbufferRtvs[5] =
		{
			m_gbufferNormalRoughnessRtv,
			m_gbufferMaterialRtv,
			m_gbufferEmissiveRtv,
			m_gbufferAlbedoRtv,
			m_gbufferPbrExtraRtv
		};
		cmd->OMSetRenderTargets(5, gbufferRtvs, FALSE, &outDsv);
		DrawMeshCapableBatches(cmd, litOptions, isLitOpaque,
			[this](auto* c) { m_litShader.BeginDeferredGBuffer(c); },
			[this](auto* c, bool) { return m_litShader.BeginMeshDeferredGBuffer(c); });
		DrawMeshCapableBatches(cmd, litOptions, isLitOpaqueEarlyDepth,
			[this](auto* c) { m_litShader.BeginDeferredGBufferEarlyDepth(c); }, noMeshPso);
		cmd->OMSetRenderTargets(1, &outRtv, FALSE, &outDsv);
		return false;
	}

	// Forward + GBuffer: 色と GBuffer を同時に書く (後段のエフェクトが GBuffer を読むため)。
	const D3D12_CPU_DESCRIPTOR_HANDLE mrt[6] =
	{
		outRtv,
		m_gbufferNormalRoughnessRtv,
		m_gbufferMaterialRtv,
		m_gbufferEmissiveRtv,
		m_gbufferAlbedoRtv,
		m_gbufferPbrExtraRtv
	};
	cmd->OMSetRenderTargets(6, mrt, FALSE, &outDsv);
	DrawMeshCapableBatches(cmd, litOptions, isLitOpaque,
		[this](auto* c) { m_litShader.BeginGBuffer(c); },
		[this](auto* c, bool) { return m_litShader.BeginMeshGBuffer(c); });
	DrawMeshCapableBatches(cmd, litOptions, isLitOpaqueEarlyDepth,
		[this](auto* c) { m_litShader.BeginGBufferEarlyDepth(c); }, noMeshPso);
	cmd->OMSetRenderTargets(1, &outRtv, FALSE, &outDsv);
	return true;
}

void StandardShader::RenderForwardPasses(ID3D12GraphicsCommandList* cmd, ForwardPassMode mode)
{
	// Deferred 後段では、Mesh Shader の PSO 準備判定に専用の関数を使い、明るい物も Mesh Shader に回す (従来どおり)。
	const bool afterDeferred = (mode == ForwardPassMode::AfterDeferredLighting);
	const char* beginFailReason = afterDeferred ? "Begin deferred-forward Mesh PSO failed" : nullptr;
	const MeshDrawOptions unlitOptions{ MeshShaderPass::Unlit,
		afterDeferred ? IsUnlitMeshPsoReady() : m_unlitShader.CanUseMeshShader(), afterDeferred, false, beginFailReason };
	const MeshDrawOptions cartoonOptions{ MeshShaderPass::Cartoon,
		afterDeferred ? IsCartoonMeshPsoReady() : m_cartoonShader.CanUseMeshShader(), afterDeferred, false, beginFailReason };

	DrawPassBatches(cmd, PassType::LitTrail, [this](auto* c) { m_litShader.BeginTrail(c); });
	DrawMeshCapableBatches(cmd, unlitOptions,
		[](const Batch& batch) { return batch.pass == PassType::UnlitOpaque && !batch.forceForeground; },
		[this](auto* c) { m_unlitShader.Begin(c); },
		[this](auto* c, bool) { return m_unlitShader.BeginMesh(c); });
	DrawPassBatches(cmd, PassType::UnlitTrail, [this](auto* c) { m_unlitShader.BeginTrail(c); });
	DrawMeshCapableBatches(cmd, cartoonOptions,
		[](const Batch& batch) { return batch.pass == PassType::CartoonOpaque; },
		[this](auto* c) { m_cartoonShader.Begin(c); },
		[this](auto* c, bool) { return m_cartoonShader.BeginMesh(c); });
	// ガラスは不透明（Lit/Unlit/Cartoon）を全部描き終えてから重ねる。
	// 先に描くと、後から描いた奥の不透明物が深度テストを通ってガラスの上に塗られてしまう。
	RenderGlassPass(cmd);
	DrawPassBatches(cmd, PassType::CartoonTrail, [this](auto* c) { m_cartoonShader.BeginTrail(c); });
	DrawPassBatches(cmd, PassType::EditorOutline, [this](auto* c) { m_cartoonShader.BeginOutline(c); });

	RenderAuraPasses(cmd);
	RenderForegroundUnlit(cmd);

	const MeshDrawOptions brightOptions{ MeshShaderPass::BrightMask,
		afterDeferred ? IsBrightMaskMeshPsoReady() : m_unlitShader.CanUseMeshShader(), true, false, beginFailReason };
	RenderBrightMask(cmd, brightOptions);
}

void StandardShader::RenderGlassPass(ID3D12GraphicsCommandList* cmd)
{
	// バッチはカメラから遠い順に並んでいる。物ごとに「裏面→表面」と2回描くと、
	// 箱や筒のような凸形状のガラスは、奥の壁→手前の壁の正しい順で重なる。
	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0 || batch.pass != PassType::LitGlass) continue;
		m_litShader.BeginGlassBackFaces(cmd);
		DrawBatch(cmd, batch);
		m_litShader.BeginGlassFrontFaces(cmd);
		DrawBatch(cmd, batch);
	}
}

void StandardShader::RenderAuraPasses(ID3D12GraphicsCommandList* cmd)
{
	// オーラは不透明を描き終えた後に additive で重ねる。
	// forceForeground は Aura パスでは「壁越しに見せる」指定なので、
	// 深度ありを先に、深度なしを後に描いて、遮蔽物越しの誘導が必ず前に出るようにする。
	for (const bool throughWall : { false, true })
	{
		bool began = false;
		for (const Batch& batch : m_batches)
		{
			if (!batch.mesh || batch.instanceNum == 0) continue;
			if (batch.pass != PassType::Aura || batch.forceForeground != throughWall) continue;
			if (!began)
			{
				if (throughWall) m_auraShader.BeginThroughWall(cmd);
				else             m_auraShader.Begin(cmd);
				began = true;
			}
			DrawBatch(cmd, batch);
		}
	}
}

void StandardShader::RenderForegroundUnlit(ID3D12GraphicsCommandList* cmd)
{
	// 選択中の Stage View 等は、全通常3Dの後に Depth Test なしで重ねる。
	// プレイヤーや建物と画面上で重なっても必ず最前面に見えるようにするため。
	bool began = false;
	for (const Batch& batch : m_batches)
	{
		if (!batch.forceForeground || batch.pass != PassType::UnlitOpaque || !batch.mesh || batch.instanceNum == 0) continue;
		if (!began)
		{
			m_unlitShader.BeginForeground(cmd);
			began = true;
		}
		DrawBatch(cmd, batch);
	}
}

void StandardShader::RenderBrightMask(ID3D12GraphicsCommandList* cmd, const MeshDrawOptions& meshOptions)
{
	if (!m_hasBrightMaskTargets || m_brightMaskRtv.ptr == 0) return;
	const bool anyBright = std::any_of(m_batches.begin(), m_batches.end(),
		[](const Batch& b) { return b.isBright && b.pass != PassType::Shadow; });
	if (!anyBright) return;

	const D3D12_CPU_DESCRIPTOR_HANDLE maskRtv = m_brightMaskRtv;
	const D3D12_CPU_DESCRIPTOR_HANDLE maskDsv = (m_brightMaskDsv.ptr != 0) ? m_brightMaskDsv : GetSceneOutputDsv();
	cmd->OMSetRenderTargets(1, &maskRtv, FALSE, &maskDsv);
	SetSceneViewport(cmd);

	// 静的・非スキンの不透明 Bright は Mesh Shader、Trail は従来描画に残す。
	DrawMeshCapableBatches(cmd, meshOptions,
		[](const Batch& batch) { return batch.isBright && batch.pass != PassType::Shadow && batch.pass != PassType::Aura && !batch.isTrail; },
		[this](auto* c) { m_unlitShader.BeginBrightMask(c); },
		[this](auto* c, bool) { return m_unlitShader.BeginMeshBrightMask(c); });

	m_unlitShader.BeginBrightMaskTrail(cmd);
	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0) continue;
		if (!batch.isBright || batch.pass == PassType::Shadow || !batch.isTrail) continue;
		DrawBatch(cmd, batch);
	}

	// オーラもブルームへ乗せる。画面へ足したのと同じ形をそのまま積む。
	bool beganAura = false;
	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0) continue;
		if (batch.pass != PassType::Aura || !batch.isBright) continue;
		if (!beganAura)
		{
			m_auraShader.Begin(cmd);
			beganAura = true;
		}
		DrawBatch(cmd, batch);
	}

	BindSceneOutputTargets(cmd);
}

void StandardShader::BeginLit()
{
	m_detailTextureTimeSec += static_cast<float>(FpsCounter::Instance().GetDeltaSeconds());
	m_mode = ShadingMode::Lit;
	m_currentPass = PassType::LitOpaque;
	if (auto* cmd = Dx12Device::Instance().GetCmdList())
		m_litShader.Begin(cmd);
}

void StandardShader::EndLit()
{
}

void StandardShader::BeginUnlit()
{
	m_mode = ShadingMode::UnLit;
	m_currentPass = PassType::UnlitOpaque;
	if (auto* cmd = Dx12Device::Instance().GetCmdList())
		m_unlitShader.Begin(cmd);
}

void StandardShader::EndUnlit()
{
}

void StandardShader::BeginCartoon()
{
	m_mode = ShadingMode::Cartoon;
	m_currentPass = PassType::CartoonOpaque;
	if (auto* cmd = Dx12Device::Instance().GetCmdList())
		m_cartoonShader.Begin(cmd);
}

void StandardShader::EndCartoon()
{
}

void StandardShader::BeginShadow()
{
	if (m_passStackDepth < kPassStackMax)
	{
		m_passStack[m_passStackDepth++] = m_currentPass;
	}
	m_currentPass = PassType::Shadow;
}


void StandardShader::EndShadow()
{
	if (m_passStackDepth > 0)
	{
		m_currentPass = m_passStack[--m_passStackDepth];
	}
	else
	{
		switch (m_mode)
		{
		default:
		case ShadingMode::Lit:     m_currentPass = PassType::LitOpaque;     break;
		case ShadingMode::UnLit:   m_currentPass = PassType::UnlitOpaque;   break;
		case ShadingMode::Cartoon: m_currentPass = PassType::CartoonOpaque; break;
		case ShadingMode::Emit:    m_currentPass = PassType::EmitOpaque;    break;
		}
	}
}


void StandardShader::BeginEditorOutlineScope(const DirectX::XMFLOAT4& color)
{
	if (IsFiniteFloat4(color))
	{
		m_editorOutlineColor = DirectX::XMFLOAT4(
			std::clamp(color.x, 0.0f, 16.0f),
			std::clamp(color.y, 0.0f, 16.0f),
			std::clamp(color.z, 0.0f, 16.0f),
			1.0f);
	}
	++m_editorOutlineScopeDepth;
}

void StandardShader::EndEditorOutlineScope()
{
	if (m_editorOutlineScopeDepth > 0) --m_editorOutlineScopeDepth;
}

void StandardShader::BeginAuraScope(const AuraParams& params)
{
	m_auraParams = params;
	++m_auraScopeDepth;
}

void StandardShader::EndAuraScope()
{
	if (m_auraScopeDepth > 0) --m_auraScopeDepth;
}

void StandardShader::BeginDissolveScope(const DissolveParams& params)
{
	m_dissolveParams = params;
	++m_dissolveScopeDepth;
}

void StandardShader::EndDissolveScope()
{
	if (m_dissolveScopeDepth > 0) --m_dissolveScopeDepth;
}

void StandardShader::BeginBrightScope()
{
	++m_brightScopeDepth;
}

void StandardShader::EndBrightScope()
{
	if (m_brightScopeDepth > 0) --m_brightScopeDepth;
}

void StandardShader::SetBrightMaskTargets(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
	m_brightMaskRtv = rtv;
	m_brightMaskDsv = dsv;
	m_hasBrightMaskTargets = (rtv.ptr != 0);
}

void StandardShader::ClearBrightMaskTargets()
{
	m_brightMaskRtv.ptr = 0;
	m_brightMaskDsv.ptr = 0;
	m_hasBrightMaskTargets = false;
}


void StandardShader::ResetMaterialTables()
{
	m_materialTableCache.clear();
	m_directTransformCache.clear();
	m_directTransformCacheLookup.clear();
	m_materialHeap.Rewind();
}
void StandardShader::SetCamera(const Camera& cam)
{
	using namespace DirectX;

	XMMATRIX view = cam.GetCameraViewMatrix();
	XMMATRIX proj = cam.GetProjMatrix();
	XMMATRIX projInv = XMMatrixInverse(nullptr, proj);

	auto camWorld = cam.GetCameraMatrix();
	DirectX::SimpleMath::Vector3 eye = camWorld.Translation();

	CameraConstantBuffer camera{};
	camera.view = XMMatrixTranspose(view);
	camera.projection = XMMatrixTranspose(proj);
	camera.inverseProjection = XMMatrixTranspose(projInv);
	camera.cameraPosition = { eye.x, eye.y, eye.z };

	DirectX::XMMATRIX I = DirectX::XMMatrixIdentity();
	DirectX::XMStoreFloat4x4(&camera.previousViewProjection, DirectX::XMMatrixTranspose(I));
	camera.currentJitterPixels = m_currJitterPx;
	camera.previousJitterPixels = m_prevJitterPx;

	const uint32_t rw = (m_outputWidth != 0) ? m_outputWidth : Dx12Device::Instance().GetWidth();
	const uint32_t rh = (m_outputHeight != 0) ? m_outputHeight : Dx12Device::Instance().GetHeight();
	camera.renderSize = { static_cast<float>(rw), static_cast<float>(rh) };
	camera.invRenderSize = {
		(rw > 0) ? 1.0f / static_cast<float>(rw) : 0.0f,
		(rh > 0) ? 1.0f / static_cast<float>(rh) : 0.0f
	};
	ApplyMeshShaderFrustumCullingConstants(camera, view, proj);
	// HZB はメインカメラ視点でしか正しくないため、シーンカメラの CB にだけ載せる。
	ApplyHzbCullingConstants(camera);
	// シースルーも同じ理由でシーンカメラだけ。影カメラの CB は強さ 0 のまま。
	ApplySeeThroughConstants(camera);

	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	const uint32_t sceneIdx = frame * kCameraCBSlotsPerFrame + 0;
	m_cbCamera.Update(camera, sceneIdx);

	m_sceneCameraCache = camera;
	m_hasSceneCameraCache = true;

	XMStoreFloat4x4(&m_sceneViewRaw, view);
	XMStoreFloat4x4(&m_sceneProjRaw, proj);
	m_hasSceneViewProjRaw = true;

	m_frustumDirty = true;
	m_frustumCache.valid = false;


}

void StandardShader::SetOutputTargets(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
	if (rtv.ptr == 0)
	{
		ClearOutputTargets();
		return;
	}

	m_outputRtv = rtv;
	m_outputDsv = dsv;
	m_hasOutputTargets = true;
	m_outputWidth = 0;
	m_outputHeight = 0;
	ClearGBufferTargets();
}

void StandardShader::SetOutputTargets(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv, uint32_t width, uint32_t height)
{
	if (rtv.ptr == 0)
	{
		ClearOutputTargets();
		return;
	}

	m_outputRtv = rtv;
	m_outputDsv = dsv;
	m_hasOutputTargets = true;
	m_outputWidth = width;
	m_outputHeight = height;
}

void StandardShader::SetGBufferTargets(
	D3D12_CPU_DESCRIPTOR_HANDLE normalRoughnessRtv,
	D3D12_CPU_DESCRIPTOR_HANDLE materialRtv,
	D3D12_CPU_DESCRIPTOR_HANDLE emissiveRtv,
	D3D12_CPU_DESCRIPTOR_HANDLE albedoRtv,
	D3D12_CPU_DESCRIPTOR_HANDLE pbrExtraRtv)
{
	m_gbufferNormalRoughnessRtv = normalRoughnessRtv;
	m_gbufferMaterialRtv = materialRtv;
	m_gbufferEmissiveRtv = emissiveRtv;
	m_gbufferAlbedoRtv = albedoRtv;
	m_gbufferPbrExtraRtv = pbrExtraRtv;
	m_hasGBufferTargets =
		normalRoughnessRtv.ptr != 0 &&
		materialRtv.ptr != 0 &&
		emissiveRtv.ptr != 0 &&
		albedoRtv.ptr != 0 &&
		pbrExtraRtv.ptr != 0;
}

void StandardShader::ClearGBufferTargets()
{
	m_gbufferNormalRoughnessRtv = {};
	m_gbufferMaterialRtv = {};
	m_gbufferEmissiveRtv = {};
	m_gbufferAlbedoRtv = {};
	m_gbufferPbrExtraRtv = {};
	m_hasGBufferTargets = false;
}

void StandardShader::SetDeferredGeometryPassEnabled(bool enabled)
{
	m_deferredGeometryPass = enabled;
}

D3D12_GPU_VIRTUAL_ADDRESS StandardShader::GetSceneCameraCbGpuAddress() const
{
	return m_cbCamera.GetGpuAddress(CameraCBIndex(m_activeFrame, 0));
}

D3D12_GPU_VIRTUAL_ADDRESS StandardShader::GetLightCbGpuAddress() const
{
	return m_cbLight.GetGpuAddress(m_activeFrame);
}

void StandardShader::ClearOutputTargets()
{
	m_outputRtv = {};
	m_outputDsv = {};
	m_hasOutputTargets = false;
	m_outputWidth = 0;
	m_outputHeight = 0;
	ClearGBufferTargets();
}

void StandardShader::SetTemporalJitterPixels(const DirectX::XMFLOAT2& currJitterPx, const DirectX::XMFLOAT2& prevJitterPx)
{
	m_currJitterPx = currJitterPx;
	m_prevJitterPx = prevJitterPx;
}


void StandardShader::SetShadowStrength(float s)
{
	if (s < 0.0f) s = 0.0f;
	if (s > 4.0f) s = 4.0f;

	m_lightData.shadowStrength = s;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}
void StandardShader::SetShadowSoftness(float softness)
{
	if (softness < 0.25f) softness = 0.25f;
	if (softness > 8.0f)  softness = 8.0f;

	m_lightData.shadowSoftness = softness;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}


void StandardShader::SetShadowBias(float b)
{
	if (b < 0.0f) b = 0.0f;
	m_lightData.shadowBias = b;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetShadowBiasWorldLimit(float meters)
{
	if (!std::isfinite(meters)) meters = 0.030f;
	m_lightData.shadowBiasWorldLimit.x = std::clamp(meters, 0.0005f, 0.50f);
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}


void StandardShader::SetShadowDistance(float d)
{
	if (d < 0.0f) d = 0.0f;
	m_shadowDistance = d;
	m_lightData.shadowDistance = d;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetShadowNormalOffset(float offset)
{
	if (offset < 0.0f) offset = 0.0f;
	if (offset > 3.0f) offset = 3.0f;
	m_lightData.shadowNormalOffset = offset;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetShadowPcfRadius(float radius)
{
	if (radius < 0.25f) radius = 0.25f;
	if (radius > 5.0f) radius = 5.0f;
	m_lightData.shadowPcfRadius = radius;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetShadowContactHardening(float value)
{
	if (value < 0.0f) value = 0.0f;
	if (value > 2.0f) value = 2.0f;
	m_lightData.shadowContactHardening = value;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetContactShadowSettings(bool enabled, float strength, float rayLength, float thickness, float fadeDistance, int debugMode, float indirectStrength, float contrast)
{
	strength = std::clamp(strength, 0.0f, 1.60f);
	rayLength = std::clamp(rayLength, 0.03f, 0.95f);
	thickness = std::clamp(thickness, 0.004f, 0.115f);
	fadeDistance = std::clamp(fadeDistance, 1.0f, 400.0f);
	debugMode = std::clamp(debugMode, 0, 7);
	indirectStrength = std::clamp(indirectStrength, 0.0f, 0.25f);
	contrast = std::clamp(contrast, 0.55f, 1.80f);

	m_lightData.shadowContactParams = DirectX::XMFLOAT4(enabled ? 1.0f : 0.0f, strength, rayLength, thickness);
	m_lightData.shadowContactParams2 = DirectX::XMFLOAT4(fadeDistance, static_cast<float>(debugMode), indirectStrength, contrast);
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetDrawDistance(float d)
{
	if (d < 0.0f) d = 0.0f;
	m_drawDistance = d;
}

void StandardShader::SetShadowCasterDistance(float d)
{
	if (d < 0.0f) d = 0.0f;
	m_shadowCasterDistance = d;
}

void StandardShader::SetCascadeLambda(float lambda)
{
	if (lambda < 0.0f) lambda = 0.0f;
	if (lambda > 1.0f) lambda = 1.0f;
	m_cascadeLambda = lambda;
	m_lightData.cascadeLambda = lambda;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetCascadeFade(float fade)
{
	if (fade < 0.0f) fade = 0.0f;
	m_cascadeFade = fade;
	m_lightData.cascadeFade = fade;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetReceiveShadowStrength(float strength)
{
	if (strength < 0.0f) strength = 0.0f;
	if (strength > 1.0f) strength = 1.0f;
	m_currShadowReceiveStrength = strength;
}

void StandardShader::SetReceiveShadowSoftness(float softness)
{
	if (softness < 0.25f) softness = 0.25f;
	if (softness > 8.0f) softness = 8.0f;
	m_currShadowSoftness = softness;
}

void StandardShader::SetAmbient(float a)
{
	if (a < 0.0f) a = 0.0f;
	m_lightData.ambientColor = { a, a, a };
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);

}

void StandardShader::SetDirectionalIntensity(float i)
{
	if (i < 0.0f) i = 0.0f;
	m_lightData.lights[0].intensity = i;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);

}

void StandardShader::SetDirectionalLight(const DirectX::XMFLOAT3& directionLightToScene, const DirectX::XMFLOAT3& color, float intensity)
{
	using namespace DirectX;

	XMVECTOR d = XMVectorSet(directionLightToScene.x, directionLightToScene.y, directionLightToScene.z, 0.0f);
	if (XMVectorGetX(XMVector3LengthSq(d)) < 1.0e-8f)
	{
		d = XMVectorSet(-0.4f, -0.8f, 0.4f, 0.0f);
	}
	d = XMVector3Normalize(d);

	XMFLOAT3 normalized{};
	XMStoreFloat3(&normalized, d);

	if (m_lightData.lightCount <= 0)
		m_lightData.lightCount = 1;

	// Slot 0 is always the environment directional light. Clear local-light-only fields
	// so a previous hot reload cannot leave spot/readability data in the main light slot.
	m_lightData.lights[0] = PointLight{};
	m_lightData.lights[0].position = normalized;
	m_lightData.lights[0].range = -1.0f;
	m_lightData.lights[0].color = {
		std::clamp(color.x, 0.0f, 4.0f),
		std::clamp(color.y, 0.0f, 4.0f),
		std::clamp(color.z, 0.0f, 4.0f)
	};
	m_lightData.lights[0].intensity = std::max(0.0f, intensity);
	m_lightData.lights[0].shadowStrength = 0.0f;
	m_lightData.lights[0].shadowBias = 0.015f;
	m_lightData.lights[0].shadowMapIndex = -1;
	m_lightData.lights[0].shadowNear = 0.10f;

	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetAdditionalLights(const PointLight* lights, int count)
{
	const int maxAdditional = (std::max)(0, kMaxLights - 1);
	count = std::clamp(count, 0, maxAdditional);
	if (!lights) count = 0;

	// EnvironmentController が毎フレーム更新する main directional light は slot 0 に残す。
	// ECS ライトは slot 1 以降だけを完全差し替えし、削除済みEntityのライトを残さない。
	int nextPointShadowIndex = 0;
	int nextExtraDirectionalShadowIndex = 0;
	for (int i = 0; i < count; ++i)
	{
		PointLight light = lights[i];
		light.position.x = std::isfinite(light.position.x) ? light.position.x : 0.0f;
		light.position.y = std::isfinite(light.position.y) ? light.position.y : 0.0f;
		light.position.z = std::isfinite(light.position.z) ? light.position.z : 0.0f;
		light.color.x = std::clamp(std::isfinite(light.color.x) ? light.color.x : 1.0f, 0.0f, 16.0f);
		light.color.y = std::clamp(std::isfinite(light.color.y) ? light.color.y : 1.0f, 0.0f, 16.0f);
		light.color.z = std::clamp(std::isfinite(light.color.z) ? light.color.z : 1.0f, 0.0f, 16.0f);
		light.intensity = std::clamp(std::isfinite(light.intensity) ? light.intensity : 0.0f, 0.0f, 100000.0f);
		light.shadowStrength = std::clamp(std::isfinite(light.shadowStrength) ? light.shadowStrength : 0.0f, 0.0f, 1.0f);
		light.shadowBias = std::clamp(std::isfinite(light.shadowBias) ? light.shadowBias : 0.015f, 0.0005f, 0.25f);
		light.shadowNear = std::clamp(std::isfinite(light.shadowNear) ? light.shadowNear : 0.10f, 0.01f, 10.0f);
		light.direction.x = std::isfinite(light.direction.x) ? light.direction.x : 0.0f;
		light.direction.y = std::isfinite(light.direction.y) ? light.direction.y : -1.0f;
		light.direction.z = std::isfinite(light.direction.z) ? light.direction.z : 0.0f;
		light.spotInnerCos = std::clamp(std::isfinite(light.spotInnerCos) ? light.spotInnerCos : -1.0f, -1.0f, 1.0f);
		light.spotOuterCos = std::clamp(std::isfinite(light.spotOuterCos) ? light.spotOuterCos : -1.0f, -1.0f, 1.0f);
		if (light.spotInnerCos < light.spotOuterCos) std::swap(light.spotInnerCos, light.spotOuterCos);
		light.spotFalloff = std::clamp(std::isfinite(light.spotFalloff) ? light.spotFalloff : 1.0f, 0.15f, 8.0f);
		light.lightType = std::clamp(light.lightType, 0, 1);
		light.shadowNormalBias = std::clamp(std::isfinite(light.shadowNormalBias) ? light.shadowNormalBias : 0.020f, 0.0f, 0.25f);
		light.shadowSoftness = std::clamp(std::isfinite(light.shadowSoftness) ? light.shadowSoftness : 1.35f, 0.35f, 4.0f);
		light.dangerReadabilityStrength = std::clamp(std::isfinite(light.dangerReadabilityStrength) ? light.dangerReadabilityStrength : 0.0f, 0.0f, 2.0f);
		light.shadowReadabilityStrength = std::clamp(std::isfinite(light.shadowReadabilityStrength) ? light.shadowReadabilityStrength : 0.0f, 0.0f, 2.0f);
		light.shadowReadabilityColor.x = std::clamp(std::isfinite(light.shadowReadabilityColor.x) ? light.shadowReadabilityColor.x : 0.18f, 0.0f, 1.0f);
		light.shadowReadabilityColor.y = std::clamp(std::isfinite(light.shadowReadabilityColor.y) ? light.shadowReadabilityColor.y : 0.30f, 0.0f, 1.0f);
		light.shadowReadabilityColor.z = std::clamp(std::isfinite(light.shadowReadabilityColor.z) ? light.shadowReadabilityColor.z : 0.58f, 0.0f, 1.0f);
		light.shadowMapIndex = -1;
		if (light.range >= 0.0f)
		{
			light.range = std::clamp(std::isfinite(light.range) ? light.range : 0.01f, 0.01f, 100000.0f);
			light.shadowNear = (std::min)(light.shadowNear, (std::max)(0.01f, light.range * 0.25f));
			using namespace DirectX;
			XMVECTOR spotDirection = XMVectorSet(light.direction.x, light.direction.y, light.direction.z, 0.0f);
			if (XMVectorGetX(XMVector3LengthSq(spotDirection)) < 1.0e-8f) spotDirection = XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f);
			spotDirection = XMVector3Normalize(spotDirection);
			XMStoreFloat3(&light.direction, spotDirection);
			if (light.shadowStrength > 0.0f && nextPointShadowIndex < kMaxPointShadowLights)
			{
				light.shadowMapIndex = nextPointShadowIndex++;
			}
			else
			{
				light.shadowStrength = 0.0f;
			}
		}
		else
		{
			using namespace DirectX;
			XMVECTOR d = XMVectorSet(light.position.x, light.position.y, light.position.z, 0.0f);
			if (XMVectorGetX(XMVector3LengthSq(d)) < 1.0e-8f)
			{
				d = XMVectorSet(-0.4f, -0.8f, 0.4f, 0.0f);
			}
			d = XMVector3Normalize(d);
			XMStoreFloat3(&light.position, d);
			light.range = -1.0f;
			// 追加平行光も影を落とせる。主平行光の4枚カスケードとは別に、
			// 1本につきTexture2DArrayの1スライスを平行投影で使う。
			// 枠が尽きた分だけ影なしへ落とす。
			if (light.shadowStrength > 0.0f &&
				nextExtraDirectionalShadowIndex < kMaxExtraDirectionalShadows)
			{
				light.shadowMapIndex = nextExtraDirectionalShadowIndex++;
			}
			else
			{
				light.shadowStrength = 0.0f;
				light.shadowMapIndex = -1;
			}
		}
		m_lightData.lights[i + 1] = light;
	}

	for (int i = count + 1; i < kMaxLights; ++i)
	{
		m_lightData.lights[i] = PointLight{};
	}

	if (m_lightData.lightCount <= 0)
	{
		m_lightData.lightCount = 1;
	}
	m_lightData.lightCount = 1 + count;
	// w は環境影の視認性強度。ECSライトの再登録で失われないよう保持する。
	const float environmentShadowReadability = m_lightData.pointShadowParams.w;
	m_lightData.pointShadowParams = DirectX::XMFLOAT4(
		static_cast<float>(m_pointShadowSize),
		m_pointShadowSize > 0 ? 1.0f / static_cast<float>(m_pointShadowSize) : 0.0f,
		static_cast<float>(nextPointShadowIndex),
		environmentShadowReadability);

	// 追加平行光の影の本数。実際の行列は UpdateShadowLight が毎フレーム作る。
	m_extraDirShadowCount = nextExtraDirectionalShadowIndex;
	m_lightData.extraDirectionalShadowParams.x =
		static_cast<float>(nextExtraDirectionalShadowIndex);

	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::ClearAdditionalLights()
{
	SetAdditionalLights(nullptr, 0);
}

void StandardShader::SetLocalEnvironmentZones(const LocalEnvironmentZone* zones, int count)
{
	count = std::clamp(count, 0, kMaxLocalEnvironmentZones);
	if (!zones) count = 0;

	for (int i = 0; i < count; ++i)
	{
		LocalEnvironmentZone zone = zones[i];
		zone.position.x = std::isfinite(zone.position.x) ? zone.position.x : 0.0f;
		zone.position.y = std::isfinite(zone.position.y) ? zone.position.y : 0.0f;
		zone.position.z = std::isfinite(zone.position.z) ? zone.position.z : 0.0f;
		zone.range = std::clamp(std::isfinite(zone.range) ? zone.range : 0.01f, 0.01f, 100000.0f);
		zone.color.x = std::clamp(std::isfinite(zone.color.x) ? zone.color.x : 0.0f, 0.0f, 16.0f);
		zone.color.y = std::clamp(std::isfinite(zone.color.y) ? zone.color.y : 0.0f, 0.0f, 16.0f);
		zone.color.z = std::clamp(std::isfinite(zone.color.z) ? zone.color.z : 0.0f, 0.0f, 16.0f);
		zone.strength = std::clamp(std::isfinite(zone.strength) ? zone.strength : 0.0f, -1.0f, 16.0f);
		zone.direction.x = std::isfinite(zone.direction.x) ? zone.direction.x : 0.0f;
		zone.direction.y = std::isfinite(zone.direction.y) ? zone.direction.y : -1.0f;
		zone.direction.z = std::isfinite(zone.direction.z) ? zone.direction.z : 0.0f;
		using namespace DirectX;
		XMVECTOR zoneDirection = XMVectorSet(zone.direction.x, zone.direction.y, zone.direction.z, 0.0f);
		if (XMVectorGetX(XMVector3LengthSq(zoneDirection)) < 1.0e-8f) zoneDirection = XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f);
		zoneDirection = XMVector3Normalize(zoneDirection);
		XMStoreFloat3(&zone.direction, zoneDirection);
		zone.spotInnerCos = std::clamp(std::isfinite(zone.spotInnerCos) ? zone.spotInnerCos : -1.0f, -1.0f, 1.0f);
		zone.spotOuterCos = std::clamp(std::isfinite(zone.spotOuterCos) ? zone.spotOuterCos : -1.0f, -1.0f, 1.0f);
		if (zone.spotInnerCos < zone.spotOuterCos) std::swap(zone.spotInnerCos, zone.spotOuterCos);
		zone.spotFalloff = std::clamp(std::isfinite(zone.spotFalloff) ? zone.spotFalloff : 1.0f, 0.15f, 8.0f);
		zone.shape = std::clamp(zone.shape, 0, 3);
		zone.edgeEmphasis = std::clamp(std::isfinite(zone.edgeEmphasis) ? zone.edgeEmphasis : 0.0f, -3.0f, 2.0f);
		zone.hazeStrength = std::clamp(std::isfinite(zone.hazeStrength) ? zone.hazeStrength : 0.0f, 0.0f, 2.0f);
		zone.hazeScale = std::clamp(std::isfinite(zone.hazeScale) ? zone.hazeScale : 0.75f, 0.02f, 8.0f);
		zone.hazeSpeed = std::clamp(std::isfinite(zone.hazeSpeed) ? zone.hazeSpeed : 0.25f, 0.0f, 4.0f);
		zone.boundaryWidth = std::clamp(std::isfinite(zone.boundaryWidth) ? zone.boundaryWidth : 0.04f, 0.01f, 0.45f);
		zone.shapeParams.x = std::clamp(std::isfinite(zone.shapeParams.x) ? zone.shapeParams.x : 1.0f, 0.0001f, 100000.0f);
		zone.shapeParams.y = std::clamp(std::isfinite(zone.shapeParams.y) ? zone.shapeParams.y : 1.0f, 0.0001f, 100000.0f);
		zone.shapeParams.z = std::clamp(std::isfinite(zone.shapeParams.z) ? zone.shapeParams.z : 1.0f, 0.0001f, 100000.0f);
		zone.edgeSoftness = std::clamp(std::isfinite(zone.edgeSoftness) ? zone.edgeSoftness : 0.0f, 0.0f, 0.45f);
		auto sanitizeRow = [](DirectX::XMFLOAT4& row, const DirectX::XMFLOAT4& fallback)
		{
			row.x = std::isfinite(row.x) ? row.x : fallback.x;
			row.y = std::isfinite(row.y) ? row.y : fallback.y;
			row.z = std::isfinite(row.z) ? row.z : fallback.z;
			row.w = std::isfinite(row.w) ? row.w : fallback.w;
		};
		sanitizeRow(zone.worldToLocalX, DirectX::XMFLOAT4(1.0f, 0.0f, 0.0f, 0.0f));
		sanitizeRow(zone.worldToLocalY, DirectX::XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f));
		sanitizeRow(zone.worldToLocalZ, DirectX::XMFLOAT4(0.0f, 0.0f, 1.0f, 0.0f));
		m_lightData.localEnvironmentZones[i] = zone;
	}

	for (int i = count; i < kMaxLocalEnvironmentZones; ++i)
	{
		m_lightData.localEnvironmentZones[i] = LocalEnvironmentZone{};
	}
	m_lightData.localEnvironmentZoneCount = count;

	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::ClearLocalEnvironmentZones()
{
	SetLocalEnvironmentZones(nullptr, 0);
}


namespace
{
	struct SpaceSkyOverrideState
	{
		float weight = 0.0f;
		DirectX::XMFLOAT3 nebulaColorA{};
		DirectX::XMFLOAT3 nebulaColorB{};
		DirectX::XMFLOAT3 deepColor{};
		float nebulaStrength = 1.0f;
		float starDensity = 1.0f;
	};
	SpaceSkyOverrideState g_spaceSkyOverride;
}

void StandardShader::SetSpaceSkyOverride(float weight,
	const DirectX::XMFLOAT3& nebulaColorA,
	const DirectX::XMFLOAT3& nebulaColorB,
	const DirectX::XMFLOAT3& deepColor,
	float nebulaStrength,
	float starDensity)
{
	g_spaceSkyOverride.weight = std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : 0.0f;
	g_spaceSkyOverride.nebulaColorA = nebulaColorA;
	g_spaceSkyOverride.nebulaColorB = nebulaColorB;
	g_spaceSkyOverride.deepColor = deepColor;
	g_spaceSkyOverride.nebulaStrength = nebulaStrength;
	g_spaceSkyOverride.starDensity = starDensity;
}

void StandardShader::ClearSpaceSkyOverride()
{
	g_spaceSkyOverride = SpaceSkyOverrideState{};
}

void StandardShader::SetSpaceSky(float amount,
	float nebulaStrength,
	float starDensity,
	float horizonGlow,
	const DirectX::XMFLOAT3& nebulaColorA,
	const DirectX::XMFLOAT3& nebulaColorB,
	const DirectX::XMFLOAT3& deepColor)
{
	auto finite = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
	auto color = [&](const DirectX::XMFLOAT3& c, float maxValue)
		{
			return DirectX::XMFLOAT4(
				std::clamp(finite(c.x, 0.0f), 0.0f, maxValue),
				std::clamp(finite(c.y, 0.0f), 0.0f, maxValue),
				std::clamp(finite(c.z, 0.0f), 0.0f, maxValue),
				1.0f);
		};

	// ゲーム側の差し替え（SetSpaceSkyOverride）があれば、その色へ寄せる。
	const SpaceSkyOverrideState& ov = g_spaceSkyOverride;
	const float w = ov.weight;
	auto mix3 = [w](const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
		{
			return DirectX::XMFLOAT3(a.x + (b.x - a.x) * w, a.y + (b.y - a.y) * w, a.z + (b.z - a.z) * w);
		};
	const float useNebulaStrength = nebulaStrength + (ov.nebulaStrength - nebulaStrength) * w;
	const float useStarDensity = starDensity + (ov.starDensity - starDensity) * w;

	m_lightData.skySpaceParams = DirectX::XMFLOAT4(
		std::clamp(finite(amount, 0.0f), 0.0f, 1.0f),
		std::clamp(finite(useNebulaStrength, 1.0f), 0.0f, 3.0f),
		std::clamp(finite(useStarDensity, 1.0f), 0.0f, 4.0f),
		std::clamp(finite(horizonGlow, 0.25f), 0.0f, 1.0f));
	m_lightData.skySpaceNebulaColorA = color(mix3(nebulaColorA, ov.nebulaColorA), 4.0f);
	m_lightData.skySpaceNebulaColorB = color(mix3(nebulaColorB, ov.nebulaColorB), 4.0f);
	// 下地はほぼ黒でよい。明るくすると宇宙ではなく霧に見える。
	m_lightData.skySpaceDeepColor = color(mix3(deepColor, ov.deepColor), 0.50f);
}

namespace
{
	float g_skyMirrorAmount = 0.0f;
	std::chrono::steady_clock::time_point g_skyMirrorStamp{};
}

void StandardShader::SetSkyMirror(float amount)
{
	g_skyMirrorAmount = std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f;
	g_skyMirrorStamp = std::chrono::steady_clock::now();
}

void StandardShader::SetSpaceSkyBodies(float amount, int variant, float celestialHours)
{
	const float a = std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f;
	// 時計は大きくなると float の精度が落ちて回転がカクつくので、天体の周期の公倍数（240時間）で折り返す。
	float hours = std::isfinite(celestialHours) ? std::fmod(celestialHours, 240.0f) : 0.0f;
	if (hours < 0.0f) hours += 240.0f;
	// 鏡の空は、ゲーム側が呼び続けている間だけ（別のシーンへ移ったら自然に消える）。
	const bool mirrorFresh = std::chrono::steady_clock::now() - g_skyMirrorStamp < std::chrono::milliseconds(300);
	const float mirror = mirrorFresh ? g_skyMirrorAmount : 0.0f;
	m_lightData.skySpaceBodies = DirectX::XMFLOAT4(hours, a, static_cast<float>(std::clamp(variant, 0, 2)), mirror);
	// 天体の glTF は、宇宙の空を使うシーンで初めて要った時に読む（描画の途中では読まない）。
	if (a > 0.0f)
		EnsureSkyBodyModels(std::clamp(variant, 0, 2));
}

void StandardShader::SetTimeOfDaySky(const DirectX::XMFLOAT3& sunDirectionSceneToSun,
	const DirectX::XMFLOAT3& sunColor,
	const DirectX::XMFLOAT3& moonColor,
	float enableBlend,
	float sunHeight,
	float sunsetFactor,
	float nightFactor,
	float preserveExternalHdriImage,
	float cloudiness,
	float rain,
	float cloudMotionTimeSec,
	const DirectX::XMFLOAT2& cloudWindDirection,
	float cloudWindSpeedScale)
{
	using namespace DirectX;

	XMVECTOR d = XMVectorSet(sunDirectionSceneToSun.x, sunDirectionSceneToSun.y, sunDirectionSceneToSun.z, 0.0f);
	if (XMVectorGetX(XMVector3LengthSq(d)) < 1.0e-8f)
	{
		d = XMVectorSet(0.35f, 0.72f, -0.45f, 0.0f);
	}
	d = XMVector3Normalize(d);

	XMFLOAT3 nd{};
	XMStoreFloat3(&nd, d);

	m_lightData.skySunDirection = XMFLOAT4(nd.x, nd.y, nd.z, std::clamp(preserveExternalHdriImage, 0.0f, 1.0f));
	m_lightData.skySunColor = XMFLOAT4(
		std::clamp(sunColor.x, 0.0f, 8.0f),
		std::clamp(sunColor.y, 0.0f, 8.0f),
		std::clamp(sunColor.z, 0.0f, 8.0f),
		std::clamp(cloudiness, 0.0f, 1.0f));
	m_lightData.skyMoonColor = XMFLOAT4(
		std::clamp(moonColor.x, 0.0f, 4.0f),
		std::clamp(moonColor.y, 0.0f, 4.0f),
		std::clamp(moonColor.z, 0.0f, 4.0f),
		std::clamp(rain, 0.0f, 1.0f));
	m_lightData.timeOfDayParams = XMFLOAT4(
		std::clamp(enableBlend, 0.0f, 1.0f),
		std::clamp(sunHeight, -1.0f, 1.0f),
		std::clamp(sunsetFactor, 0.0f, 1.0f),
		std::clamp(nightFactor, 0.0f, 1.0f));
	{
		DirectX::XMVECTOR w = DirectX::XMVectorSet(cloudWindDirection.x, cloudWindDirection.y, 0.0f, 0.0f);
		if (DirectX::XMVectorGetX(DirectX::XMVector2LengthSq(w)) < 1.0e-8f)
		{
			w = DirectX::XMVectorSet(0.85f, 0.30f, 0.0f, 0.0f);
		}
		w = DirectX::XMVector2Normalize(w);
		DirectX::XMFLOAT2 wind{};
		DirectX::XMStoreFloat2(&wind, w);
		m_lightData.skyCloudMotion = XMFLOAT4(
			std::max(0.0f, cloudMotionTimeSec),
			wind.x,
			wind.y,
			std::max(0.0f, cloudWindSpeedScale));
	}

	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetEnvironmentShadowReadability(float strength)
{
	strength = std::clamp(std::isfinite(strength) ? strength : 0.0f, 0.0f, 1.5f);
	m_lightData.pointShadowParams.w = strength;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetEnvironmentShadowOutline(float strength, float width, float darkness)
{
	strength = std::clamp(std::isfinite(strength) ? strength : 0.0f, 0.0f, 1.8f);
	width = std::clamp(std::isfinite(width) ? width : 1.85f, 0.5f, 2.8f);
	darkness = std::clamp(std::isfinite(darkness) ? darkness : 0.86f, 0.0f, 1.0f);
	m_lightData.localEnvironmentZonePadding = DirectX::XMFLOAT3(strength, width, darkness);
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetPbrIblStrength(float diffuseStrength, float specularStrength, float exposure)
{
	diffuseStrength = std::clamp(diffuseStrength, 0.0f, 1.5f);
	specularStrength = std::clamp(specularStrength, 0.0f, 1.5f);
	exposure = std::clamp(exposure, 0.0f, 2.0f);

	m_lightData.iblDiffuseStrength = diffuseStrength;
	m_lightData.iblSpecularStrength = specularStrength;
	m_lightData.environmentExposure = exposure;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetPbrEnvironmentColors(const DirectX::XMFLOAT3& ground, const DirectX::XMFLOAT3& horizon, const DirectX::XMFLOAT3& zenith)
{
	m_lightData.environmentGroundColor = DirectX::XMFLOAT4(ground.x, ground.y, ground.z, 1.0f);
	m_lightData.environmentHorizonColor = DirectX::XMFLOAT4(horizon.x, horizon.y, horizon.z, 1.0f);
	m_lightData.environmentZenithColor = DirectX::XMFLOAT4(zenith.x, zenith.y, zenith.z, 1.0f);
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetSkyboxIntensity(float intensity)
{
	m_lightData.skyboxIntensity = std::clamp(intensity, 0.0f, 2.0f);
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetIblRotationY(float radians)
{
	m_lightData.iblRotationY = radians;
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

void StandardShader::SetIblMapBlend(float blend)
{
	m_lightData.iblPadding = std::clamp(blend, 0.0f, 1.0f);
	const uint32_t frame = Dx12Device::Instance().GetFrameIndex();
	m_cbLight.Update(m_lightData, frame);
}

bool StandardShader::LoadHdriEnvironment(const std::string& pathUtf8)
{
	m_lastHdriStatus.clear();
	if (pathUtf8.empty())
	{
		m_lastHdriStatus = "No HDRI path was specified.";
		return false;
	}

	HdriSource newSource{};
	std::string status;
	if (!LoadRadianceHdriDownsampled(pathUtf8, kRuntimeMaxStoredHdriWidth, newSource, status, nullptr))
	{
		m_lastHdriStatus = status.empty() ? "HDRI load failed." : status;
		Debug::Logger::Instance().Error("StandardShader", "%s", m_lastHdriStatus.c_str());
		return false;
	}

	m_hdri = std::move(newSource);

	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev)
	{
		m_lastHdriStatus = "HDRI loaded on CPU, but D3D12 device was not ready.";
		return true;
	}

	// On cold startup there is no previous IBL resource to protect, so avoid an unnecessary
	// GPU fence wait. Runtime replacements still wait before releasing descriptors/resources.
	if (m_ibl.valid && !Dx12Device::Instance().WaitForGpu(1000))
	{
		m_lastHdriStatus = "HDRI CPU load finished, but GPU did not become idle within 1 second.";
		return false;
	}
	const bool ok = InitIblResources(dev, true);
	if (ok)
	{
		m_lastHdriStatus = "HDRI loaded as fast preview. Press Rebuild Real IBL Maps for higher quality reflections.";
	}
	else
	{
		m_lastHdriStatus = "HDRI loaded, but IBL resource creation failed. Procedural/analytic fallback may be used.";
	}
	return ok;
}

void StandardShader::ClearHdriEnvironment()
{
	if (m_hdriAsync)
	{
		m_hdriAsync->requestId.fetch_add(1);
	}
	m_lastHdriStatus = "Using procedural sky.";
	m_hdri = HdriSource{};
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (dev)
	{
		if (Dx12Device::Instance().WaitForGpu(1000))
		{
			InitIblResources(dev);
		}
		else
		{
			m_lastHdriStatus = "Switched to procedural sky on CPU, but GPU did not become idle within 1 second.";
		}
	}
}

bool StandardShader::RebuildRealIblResources()
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;

	// Runtime rebuilds must wait before replacing live IBL resources. Cold startup has none yet.
	if (m_ibl.valid && !Dx12Device::Instance().WaitForGpu(1000))
	{
		m_lastHdriStatus = "IBL rebuild skipped because GPU did not become idle within 1 second.";
		return false;
	}
	const bool ok = InitIblResources(dev);
	m_lastHdriStatus = ok ? "IBL maps rebuilt." : "IBL map rebuild failed.";
	return ok;
}

D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::GetShadowMapSrvGpuHandle() const
{
	if (m_shadowSrvIndex == UINT32_MAX)
	{
		D3D12_GPU_DESCRIPTOR_HANDLE h{};
		h.ptr = 0;
		return h;
	}
	return gSrvAllocator.GetGpuHandle(m_shadowSrvIndex);
}

D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::GetPointShadowMapSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE h{};
	h.ptr = 0;
	if (m_pointShadowSrvIndex == UINT32_MAX) return h;
	return gSrvAllocator.GetGpuHandle(m_pointShadowSrvIndex);
}

D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::GetIrradianceMapSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE h{};
	h.ptr = 0;
	if (m_ibl.irradianceSrvIndex == UINT32_MAX) return h;
	return gSrvAllocator.GetGpuHandle(m_ibl.irradianceSrvIndex);
}

D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::GetPrefilteredEnvMapSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE h{};
	h.ptr = 0;
	if (m_ibl.prefilteredSrvIndex == UINT32_MAX) return h;
	return gSrvAllocator.GetGpuHandle(m_ibl.prefilteredSrvIndex);
}

D3D12_GPU_DESCRIPTOR_HANDLE StandardShader::GetBrdfLutSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE h{};
	h.ptr = 0;
	if (m_ibl.brdfLutSrvIndex == UINT32_MAX) return h;
	return gSrvAllocator.GetGpuHandle(m_ibl.brdfLutSrvIndex);
}

DirectX::XMFLOAT3 StandardShader::AddBrightEmissive(const DirectX::XMFLOAT3& e) const
{
	if (m_brightScopeDepth <= 0) return e;

	return DirectX::XMFLOAT3(
		e.x + m_brightEmissiveAdd,
		e.y + m_brightEmissiveAdd,
		e.z + m_brightEmissiveAdd
	);
}

namespace
{
	// 影用の深度テクスチャ配列と、スライスごとの DSV を作る (平行光カスケード / 点光源キューブ共通)。
	bool CreateShadowDepthArray(
		ID3D12Device* dev, UINT width, UINT height, UINT sliceCount,
		Microsoft::WRL::ComPtr<ID3D12Resource>& resource,
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& dsvHeap,
		D3D12_CPU_DESCRIPTOR_HANDLE* dsvHandles)
	{
		D3D12_RESOURCE_DESC td{};
		td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		td.Width = width;
		td.Height = height;
		td.DepthOrArraySize = static_cast<UINT16>(sliceCount);
		td.MipLevels = 1;
		td.Format = DXGI_FORMAT_R32_TYPELESS;
		td.SampleDesc.Count = 1;
		td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

		D3D12_CLEAR_VALUE clear{};
		clear.Format = DXGI_FORMAT_D32_FLOAT;
		clear.DepthStencil.Depth = 1.0f;

		D3D12_HEAP_PROPERTIES hp{};
		hp.Type = D3D12_HEAP_TYPE_DEFAULT;
		if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &clear,
			IID_PPV_ARGS(resource.ReleaseAndGetAddressOf()))))
			return false;

		D3D12_DESCRIPTOR_HEAP_DESC hd{};
		hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
		hd.NumDescriptors = sliceCount;
		hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(dsvHeap.ReleaseAndGetAddressOf()))))
			return false;

		const UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
		const D3D12_CPU_DESCRIPTOR_HANDLE base = dsvHeap->GetCPUDescriptorHandleForHeapStart();
		for (UINT slice = 0; slice < sliceCount; ++slice)
		{
			dsvHandles[slice] = base;
			dsvHandles[slice].ptr += static_cast<SIZE_T>(inc) * static_cast<SIZE_T>(slice);
			D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
			dsv.Format = DXGI_FORMAT_D32_FLOAT;
			dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
			dsv.Texture2DArray.MipSlice = 0;
			dsv.Texture2DArray.FirstArraySlice = slice;
			dsv.Texture2DArray.ArraySize = 1;
			dev->CreateDepthStencilView(resource.Get(), &dsv, dsvHandles[slice]);
		}
		return true;
	}
}

bool StandardShader::Init()
{
	m_shaderReload = ShaderHotReload::Instance().Register("StandardShader", [this]() { return ReloadPipelines(); });
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();

	// SRV ディスクリプタヒープを準備する。
	if (!gSrvAllocator.GetHeap()) gSrvAllocator.Init(dev, kGlobalSrvDescriptorCapacity);
	else gSrvAllocator.EnsureCapacity(kGlobalSrvDescriptorCapacity);

	if (!InitShadowMapResources(dev)) return false;

	// マテリアル用 descriptor table heap（t0=base, t1=shadow, t2=normal, t3=height）。
	// 1マテリアルテーブルあたり4 descriptor。多くのプロジェクトでは十分な容量。
	if (!m_materialHeap.Init(dev, kMaterialDescriptorHeapCapacity)) return false;
	m_materialTableCache.reserve(kDefaultMaterialTableReserve);
	// HZB(t38) 用に先頭 1 枚を予約する。Rewind() では巻き戻らない。
	m_hzbSrvCpu = m_materialHeap.AllocateReservedCpu(1);
	m_hzbSrvGpu = m_materialHeap.CpuToGpu(m_hzbSrvCpu);
	RefreshHzbDescriptor();

	if (!CreateStandardRootSignature(dev, m_rootSignature)) return false;
	// 実 IBL 環境描画用の Skybox PSO。
	if (!InitSkyboxPipeline(dev)) return false;
	// 宇宙の天体（glTF）。作れなくても空だけで動くので、失敗しても止めない。
	InitSkyBodyPipelines(dev);
	if (!InitShaderPipelines(dev)) return false;

	if (!m_cbCamera.Init(dev, kFrameCount * kCameraCBSlotsPerFrame)) return false;
	if (!m_cbLight.Init(dev, kFrameCount)) return false;
	static constexpr uint32_t kBoneCBPerFrame = 256;
	if (!m_cbBones.Init(dev, kFrameCount * kBoneCBPerFrame)) return false;
	if (!m_cbSkyBodies.Init(dev, kFrameCount * kSkyBodyDrawsPerFrame)) return false;

	WriteInitialCameraConstants();
	ResetDefaultLightData();

	return m_velocityShader.Init(dev, m_rootSignature.Get());
}

// 主平行光カスケード + 追加平行光 (Texture2DArray) と、点光源キューブ配列の影マップ。
bool StandardShader::InitShadowMapResources(ID3D12Device* dev)
{
	// 先頭 kCascadeCount 枚が主平行光のカスケード、残りが追加平行光1本につき1枚。
	if (!CreateShadowDepthArray(dev, m_shadowWidth, m_shadowHeight, kShadowMapSliceCount,
		m_shadowMap, m_shadowDsvHeap, m_shadowDsv))
		return false;

	m_shadowSrvIndex = gSrvAllocator.Allocate();
	D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = DXGI_FORMAT_R32_FLOAT;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Texture2DArray.MipLevels = 1;
	srv.Texture2DArray.ArraySize = kShadowMapSliceCount;
	dev->CreateShaderResourceView(m_shadowMap.Get(), &srv, gSrvAllocator.GetCpuHandle(m_shadowSrvIndex));

	if (!CreateShadowDepthArray(dev, m_pointShadowSize, m_pointShadowSize, kMaxPointShadowLights * kPointShadowFaceCount,
		m_pointShadowMap, m_pointShadowDsvHeap, m_pointShadowDsv))
		return false;

	m_pointShadowSrvIndex = gSrvAllocator.Allocate();
	D3D12_SHADER_RESOURCE_VIEW_DESC cubeSrv{};
	cubeSrv.Format = DXGI_FORMAT_R32_FLOAT;
	cubeSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
	cubeSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	cubeSrv.TextureCubeArray.MipLevels = 1;
	cubeSrv.TextureCubeArray.NumCubes = kMaxPointShadowLights;
	dev->CreateShaderResourceView(m_pointShadowMap.Get(), &cubeSrv, gSrvAllocator.GetCpuHandle(m_pointShadowSrvIndex));
	return true;
}

// Lit / Unlit / Cartoon / Aura / Shadow の各 PSO。
bool StandardShader::InitShaderPipelines(ID3D12Device* dev)
{
	ID3D12RootSignature* rootSignature = m_rootSignature.Get();
	if (!m_litShader.Init(dev, rootSignature)) return false;
	if (!m_unlitShader.Init(dev, rootSignature)) return false;
	if (!m_cartoonShader.Init(dev, rootSignature)) return false;
	// オーラは演出専用。PSO作成に失敗しても本編の描画は成立するので、
	// ここでエンジン初期化ごと落とさず、オーラだけ出ない状態で続行する。
	if (!m_auraShader.Init(dev, rootSignature))
	{
		Debug::Logger::Instance().Warn("StandardShader", "AuraShader init failed. Model aura will be skipped.");
	}
	return m_shadowShader.Init(dev, rootSignature);
}

// 最初のフレームの Camera 定数 (実カメラが設定されるまでの仮値)。
void StandardShader::WriteInitialCameraConstants()
{
	using namespace DirectX;
	const auto& device = Dx12Device::Instance();
	const float fovY = XMConvertToRadians(60.0f);
	const XMVECTOR eye = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
	const XMVECTOR at = XMVectorSet(0.0f, 0.5f, 0.0f, 1.0f);
	const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
	const XMMATRIX view = XMMatrixLookAtLH(eye, at, up);
	const XMMATRIX proj = XMMatrixPerspectiveFovLH(fovY, device.GetAspectRatio(), 0.1f, 1000.0f);

	CameraConstantBuffer camera{};
	camera.view = XMMatrixTranspose(view);
	camera.projection = XMMatrixTranspose(proj);
	camera.inverseProjection = XMMatrixTranspose(XMMatrixInverse(nullptr, proj));
	camera.cameraPosition = { 0.0f, 2.0f, -5.0f };
	XMStoreFloat4x4(&camera.previousViewProjection, XMMatrixTranspose(XMMatrixIdentity()));
	camera.currentJitterPixels = { 0.0f, 0.0f };
	camera.previousJitterPixels = { 0.0f, 0.0f };
	const auto width = device.GetWidth();
	const auto height = device.GetHeight();
	camera.renderSize = { static_cast<float>(width), static_cast<float>(height) };
	camera.invRenderSize = {
		(width > 0) ? 1.0f / static_cast<float>(width) : 0.0f,
		(height > 0) ? 1.0f / static_cast<float>(height) : 0.0f
	};
	ApplyMeshShaderFrustumCullingConstants(camera, view, proj);

	for (uint32_t f = 0; f < kFrameCount; ++f)
		m_cbCamera.Update(camera, CameraCBIndex(f, 0));
}

// 既定のライト・影・環境パラメータを m_lightData へ入れ、全フレームの Light 定数へ書く。
void StandardShader::ResetDefaultLightData()
{
	ZeroMemory(&m_lightData, sizeof(m_lightData));
	m_lightData.ambientColor = { 0.18f, 0.18f, 0.18f };
	m_lightData.lightCount = 1;

	auto& sun = m_lightData.lights[0];
	sun.position = DirectX::XMFLOAT3(-0.4f, -0.8f, 0.4f);
	sun.range = -1.0f; // 平行光。
	sun.color = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
	sun.intensity = kDefaultDirectionalLightIntensity; // PBRに合わせた既定の平行光強度。
	sun.shadowMapIndex = -1;
	sun.shadowNear = 0.10f;

	m_lightData.shadowMapSize = { (float)m_shadowWidth, (float)m_shadowHeight };
	m_lightData.shadowBias = 0.00045f;
	m_lightData.shadowStrength = 0.78f;
	m_lightData.shadowSoftness = 1.35f;
	m_lightData.shadowDistance = m_shadowDistance;
	m_lightData.cascadeLambda = m_cascadeLambda;
	m_lightData.cascadeFade = m_cascadeFade;
	m_lightData.shadowNormalOffset = 0.35f;
	m_lightData.shadowPcfRadius = 1.20f;
	m_lightData.shadowContactHardening = 0.35f;
	m_lightData.shadowContactParams = DirectX::XMFLOAT4(1.0f, 1.18f, 0.66f, 0.070f);
	m_lightData.shadowContactParams2 = DirectX::XMFLOAT4(150.0f, 0.0f, 0.12f, 0.86f);
	const float cascadeTexel = 120.0f / (float)m_shadowWidth;
	m_lightData.cascadeTexelSize = { cascadeTexel, cascadeTexel, cascadeTexel, cascadeTexel };
	m_lightData.emissiveStrength = 1.0f;
	m_lightData.iblDiffuseStrength = 0.64f;
	m_lightData.iblSpecularStrength = 0.24f;
	m_lightData.environmentExposure = 0.86f;
	m_lightData.pbrMaxReflectionLod = 5.0f;
	m_lightData.environmentGroundColor = DirectX::XMFLOAT4(0.055f, 0.060f, 0.065f, 1.0f);
	m_lightData.environmentHorizonColor = DirectX::XMFLOAT4(0.54f, 0.66f, 0.78f, 1.0f);
	m_lightData.environmentZenithColor = DirectX::XMFLOAT4(0.16f, 0.31f, 0.56f, 1.0f);
	m_lightData.skyboxIntensity = 0.72f;
	m_lightData.iblRotationY = 0.0f;
	m_lightData.skySunDirection = DirectX::XMFLOAT4(0.35f, 0.72f, -0.45f, 0.0f);
	m_lightData.skySunColor = DirectX::XMFLOAT4(1.0f, 0.92f, 0.78f, 1.0f);
	m_lightData.skyMoonColor = DirectX::XMFLOAT4(0.22f, 0.30f, 0.48f, 1.0f);
	m_lightData.timeOfDayParams = DirectX::XMFLOAT4(0.0f, 0.72f, 0.0f, 0.0f);
	m_lightData.skyCloudMotion = DirectX::XMFLOAT4(0.0f, 0.85f, 0.30f, 0.010f);
	m_lightData.pointShadowParams = DirectX::XMFLOAT4(
		static_cast<float>(m_pointShadowSize),
		m_pointShadowSize > 0 ? 1.0f / static_cast<float>(m_pointShadowSize) : 0.0f,
		0.0f, 0.0f);

	// Do not bake procedural IBL here. Application::CreateDevice() immediately decides whether
	// startup uses an HDRI or procedural sky. Baking here used to generate procedural maps and
	// then throw them away and generate HDRI maps again on every cold process launch.
	// Keep the analytic fallback until that startup decision is known.
	m_ibl.valid = false;
	m_lightData.useIblMaps = 0;

	for (uint32_t f = 0; f < kFrameCount; ++f)
		m_cbLight.Update(m_lightData, f);
}

void StandardShader::Term()
{
	m_shaderReload.Reset();
	if (m_hdriAsync && m_hdriAsync->future.valid())
	{
		m_hdriAsync->future.wait();
		m_hdriAsync->loading.store(false);
	}

	m_cbCamera.Term();
	m_cbLight.Term();
	m_cbBones.Term();

	for (uint32_t f = 0; f < kFrameCount; ++f)
	{
		if (m_objectBuffer[f] && m_objectMapped[f])
		{
			m_objectBuffer[f]->Unmap(0, nullptr);
			m_objectMapped[f] = nullptr;
		}

		m_objectBuffer[f].Reset();
		m_objectBufferSize[f] = 0;
	}

	m_materialTableCache.clear();
	m_directTransformCache.clear();
	m_directTransformCacheLookup.clear();
	m_materialHeap.Reset();
	ReleaseIblResources();
	m_skyboxPso.Reset();
	ReleaseSkyBodyResources();

	m_litShader.Term();
	m_unlitShader.Term();
	m_cartoonShader.Term();
	m_auraShader.Term();

	m_rootSignature.Reset();

	m_shadowShader.Term();
	m_shadowMap.Reset();
	m_shadowDsvHeap.Reset();
	m_pointShadowMap.Reset();
	m_pointShadowDsvHeap.Reset();

	m_velocityShader.Term();

}


void StandardShader::BeginVelocity(const DirectX::XMFLOAT4X4& prevViewProjT,
	const DirectX::XMFLOAT2& currJitterPx,
	const DirectX::XMFLOAT2& prevJitterPx,
	UINT renderWidth,
	UINT renderHeight)
{
	m_prevViewProjT = prevViewProjT;
	m_currJitterPx = currJitterPx;
	m_prevJitterPx = prevJitterPx;
	m_mvWidth = renderWidth;
	m_mvHeight = renderHeight;
	m_hasVelocityParams = true;
	ResetVelocityMeshShaderPassStats();

	m_currentPass = PassType::Velocity;

}

// Velocity パス: 動いた物の前フレーム位置との差をモーションベクトル RT へ描く。
// 本編の ObjectData の後ろに Velocity 用の ObjectData を追記し、Mesh Shader が使えるバッチはそちらで描く。
void StandardShader::EndVelocity()
{
	ID3D12GraphicsCommandList* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;

	size_t directBatchCount = 0;
	const size_t directObjectCount = CountVelocityDirectObjects(directBatchCount);
	const std::vector<const PendingInstance*>& velocityInstances = CollectVelocityInstances();
	if (velocityInstances.empty() && directObjectCount == 0)
	{
		m_velocityMeshShaderDiagnostics.lastStatus = "no velocity instances";
		FinishVelocityPass();
		return;
	}

	m_activeFrame = Dx12Device::Instance().GetFrameIndex();
	SetupVelocityRenderState(cmd);
	ResetVelocityMeshShaderPassStats();

	const UINT packedObjectCount = BuildVelocityBatches(velocityInstances, directBatchCount);
	// Velocity の描画待ちは m_objectData へ詰め終えたので、ここで描画待ちから外す。
	m_pending.erase(
		std::remove_if(m_pending.begin(), m_pending.end(), [](const PendingInstance& p) { return p.pass == PassType::Velocity; }),
		m_pending.end());

	const UINT baseBytes = static_cast<UINT>(m_objectDataCountThisFrame[m_activeFrame] * sizeof(ObjectDataGPU));
	if (!UploadVelocityObjectData(baseBytes, packedObjectCount))
	{
		FinishVelocityPass();
		return;
	}
	cmd->SetGraphicsRootShaderResourceView(4, m_objectBuffer[m_activeFrame]->GetGPUVirtualAddress() + baseBytes);

	DrawVelocityBatches(cmd);

	m_velocityMeshShaderDiagnostics.lastStatus = (m_velocityMeshShaderDiagnostics.meshShaderDispatches > 0)
		? "Velocity Mesh Shader path used"
		: ((m_velocityMeshShaderDiagnostics.indexedFallbacks > 0) ? "Velocity indexed fallback used" : "Velocity rendered without mesh shader candidates");
	FinishVelocityPass();
}

void StandardShader::FinishVelocityPass()
{
	m_currentPass = PassType::LitOpaque;
	m_hasVelocityParams = false;
}

bool StandardShader::IsVelocityDirectBatch(const DirectBatch& direct) const
{
	return direct.batch.pass == PassType::Velocity && HasValidDirectObjectRange(direct);
}

size_t StandardShader::CountVelocityDirectObjects(size_t& outBatchCount) const
{
	size_t objectCount = 0;
	outBatchCount = 0;
	for (const DirectBatch& direct : m_directBatches)
	{
		if (!IsVelocityDirectBatch(direct)) continue;
		objectCount += direct.objectCount;
		++outBatchCount;
	}
	return objectCount;
}

const std::vector<const StandardShader::PendingInstance*>& StandardShader::CollectVelocityInstances()
{
	// 描画待ちをコピーせず、ポインタで集めて並べ替える (描画は1スレッドからしか呼ばれないので static で使い回す)。
	static std::vector<const PendingInstance*> velocityInstances;
	velocityInstances.clear();
	for (const PendingInstance& inst : m_pending)
	{
		if (inst.pass == PassType::Velocity)
			velocityInstances.push_back(&inst);
	}
	// 同じ状態の物が隣り合うように並べ、Batch を大きくする。
	std::sort(velocityInstances.begin(), velocityInstances.end(),
		[](const PendingInstance* pa, const PendingInstance* pb)
		{
			const PendingInstance& a = *pa;
			const PendingInstance& b = *pb;
			if (a.mesh != b.mesh) return a.mesh < b.mesh;
			if (a.texture != b.texture) return a.texture < b.texture;
			if (a.isSkinned != b.isSkinned) return a.isSkinned < b.isSkinned;
			if (a.selectedLod != b.selectedLod) return a.selectedLod < b.selectedLod;
			return a.boneIdx < b.boneIdx;
		});
	return velocityInstances;
}

void StandardShader::SetupVelocityRenderState(ID3D12GraphicsCommandList* cmd)
{
	cmd->SetGraphicsRootSignature(m_rootSignature.Get());
	cmd->OMSetRenderTargets(1, &m_outputRtv, FALSE, &m_outputDsv);

	// Begin() と同じ出力先に合わせる。BeginVelocity で描画サイズを渡されていればそちらを使う。
	UINT width = (m_outputWidth != 0) ? static_cast<UINT>(m_outputWidth) : Dx12Device::Instance().GetWidth();
	UINT height = (m_outputHeight != 0) ? static_cast<UINT>(m_outputHeight) : Dx12Device::Instance().GetHeight();
	if (m_mvWidth != 0 && m_mvHeight != 0)
	{
		width = m_mvWidth;
		height = m_mvHeight;
	}
	SetFullViewport(cmd, width, height);

	// Velocity パス用に、シーンカメラの CameraCB へ前フレーム行列とジッターを入れる。
	if (m_hasSceneCameraCache)
	{
		CameraConstantBuffer cam = m_sceneCameraCache;
		cam.previousViewProjection = m_prevViewProjT;
		cam.currentJitterPixels = m_currJitterPx;
		cam.previousJitterPixels = m_prevJitterPx;
		cam.renderSize = { static_cast<float>(width), static_cast<float>(height) };
		cam.invRenderSize = { 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height) };
		m_cbCamera.Update(cam, CameraCBIndex(m_activeFrame, 0));
	}

	m_velocityMeshShaderDiagnostics.hasPrevViewProj = m_hasVelocityParams;
	m_velocityMeshShaderDiagnostics.renderSizeValid = (width > 0 && height > 0);
	m_velocityMeshShaderDiagnostics.jitterValid = std::isfinite(m_currJitterPx.x) && std::isfinite(m_currJitterPx.y) &&
		std::isfinite(m_prevJitterPx.x) && std::isfinite(m_prevJitterPx.y);

	cmd->SetGraphicsRootConstantBufferView(0, m_cbCamera.GetGpuAddress(CameraCBIndex(m_activeFrame, 0)));
	cmd->SetGraphicsRootConstantBufferView(2, m_cbLight.GetGpuAddress(m_activeFrame));
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	BindHzbTable(cmd);
}

StandardShader::Batch StandardShader::MakeVelocityBatch(const PendingInstance& inst, UINT baseIndex)
{
	// Velocity は位置だけを描くので、ベースカラー (アルファ抜き用) 以外のテクスチャは使わない。
	Batch b{};
	b.mesh = inst.mesh;
	b.texture = inst.texture;
	b.baseIndex = baseIndex;
	b.pass = PassType::Velocity;
	b.isSkinned = inst.isSkinned;
	b.boneIdx = inst.boneIdx;
	b.selectedLod = inst.selectedLod;
	b.forcedLod = inst.forcedLod;
	b.shadowLodBias = inst.shadowLodBias;
	b.lodSwitchDistance[0] = inst.lodSwitchDistance[0];
	b.lodSwitchDistance[1] = inst.lodSwitchDistance[1];
	b.lodSwitchDistance[2] = inst.lodSwitchDistance[2];
	b.lodHysteresis = inst.lodHysteresis;
	b.lodSelectionNote = inst.lodSelectionNote;
	return b;
}

bool StandardShader::IsSameVelocityBatchState(const Batch& b, const PendingInstance& inst)
{
	return b.mesh == inst.mesh &&
		b.texture == inst.texture &&
		b.isSkinned == inst.isSkinned &&
		b.boneIdx == inst.boneIdx &&
		b.selectedLod == inst.selectedLod;
}

StandardShader::ObjectDataGPU StandardShader::MakeVelocityObjectData(const PendingInstance& inst)
{
	ObjectDataGPU obj{};
	obj.world = inst.world;
	obj.prevWorld = inst.prevWorld;
	obj.color = inst.color;
	obj.emissive = inst.emissive;
	obj.metallic = inst.metallic;
	obj.roughness = inst.roughness;
	obj.pbrExtra0 = DirectX::XMFLOAT4(inst.ior, inst.specularStrength, inst.aoStrength, inst.clearcoat);
	obj.pbrExtra1 = DirectX::XMFLOAT4(inst.transmission, inst.waterOpacity, inst.waterTintStrength, inst.waterMaterialMask);
	obj.meshDeform0 = inst.meshDeform0;
	obj.meshDeform1 = inst.meshDeform1;
	obj.meshDeform2 = inst.meshDeform2;
	obj.meshDeform3 = inst.meshDeform3;
	obj.meshDeform4 = inst.meshDeform4;
	obj.meshDeform5 = inst.meshDeform5;
	// 2 = テクスチャ使用かつアルファブレンド。シェーダー側で 0.5 のclipを飛ばす。
	obj.useTexture = inst.useTexture ? (inst.alphaBlend ? 2u : 1u) : 0u;
	obj.isSkinned = inst.isSkinned ? 1u : 0u;
	// 法線・視差・UV変換は Velocity では使わない。既定値が 0 でない項目も明示的に切る。
	obj.pomHeightScale = 0.0f;
	obj.pomMinLayers = 0.0f;
	obj.pomMaxLayers = 0.0f;
	obj.pomMaxTexCoordOffset = 0.0f;
	obj.normalMapStrength = 0.0f;
	obj.detailUvAnimation = DirectX::XMFLOAT4(0.0f, 0.0f, m_detailTextureTimeSec, 0.0f);
	obj.shadowReceiveStrength = inst.shadowReceiveStrength;
	obj.shadowSoftness = inst.shadowSoftness;
	return obj;
}

UINT StandardShader::BuildVelocityBatches(const std::vector<const PendingInstance*>& velocityInstances, size_t directBatchCount)
{
	m_batches.clear();
	m_objectData.clear();
	m_batches.reserve(velocityInstances.size() + directBatchCount);
	m_objectData.reserve(velocityInstances.size());

	// 並んだ順に、同じ状態が続く間は1つの Batch へまとめる。
	UINT base = 0;
	Batch cur{};
	bool hasCur = false;
	for (const PendingInstance* inst : velocityInstances)
	{
		if (!hasCur || !IsSameVelocityBatchState(cur, *inst))
		{
			if (hasCur) m_batches.push_back(cur);
			cur = MakeVelocityBatch(*inst, base);
			hasCur = true;
		}
		if (NearlySameMatrix(inst->world, inst->prevWorld))
		{
			++m_velocityMeshShaderDiagnostics.missingPrevWorldInstances;
		}
		m_objectData.push_back(MakeVelocityObjectData(*inst));
		++base;
		++cur.instanceNum;
	}
	if (hasCur) m_batches.push_back(cur);

	// DrawModelInstances fast path から来た Velocity batch は、描画待ちの分類・ソートを通さずここで直接つなげる。
	for (const DirectBatch& direct : m_directBatches)
	{
		if (!IsVelocityDirectBatch(direct)) continue;
		Batch b = direct.batch;
		b.baseIndex = base;
		b.instanceNum = direct.objectCount;
		m_batches.push_back(b);
		base += b.instanceNum;
	}
	return base;
}

bool StandardShader::UploadVelocityObjectData(UINT baseBytes, UINT packedObjectCount)
{
	// 本編の ObjectData (先頭 baseBytes) の後ろへ追記する。
	if (!EnsureObjectBufferCapacity(baseBytes + packedObjectCount * static_cast<UINT>(sizeof(ObjectDataGPU)))) return false;

	if (!m_objectMapped[m_activeFrame])
	{
		void* mapped = nullptr;
		const D3D12_RANGE noRead{ 0, 0 };
		m_objectBuffer[m_activeFrame]->Map(0, &noRead, &mapped);
		m_objectMapped[m_activeFrame] = mapped;
	}

	auto* uploadDst = static_cast<uint8_t*>(m_objectMapped[m_activeFrame]) + baseBytes;
	if (!m_objectData.empty())
	{
		std::memcpy(uploadDst, m_objectData.data(), m_objectData.size() * sizeof(ObjectDataGPU));
		uploadDst += m_objectData.size() * sizeof(ObjectDataGPU);
	}
	for (const DirectBatch& direct : m_directBatches)
	{
		if (!IsVelocityDirectBatch(direct)) continue;
		const size_t bytes = static_cast<size_t>(direct.objectCount) * sizeof(ObjectDataGPU);
		std::memcpy(uploadDst, m_directObjectData.data() + direct.objectStart, bytes);
		uploadDst += bytes;
	}
	return true;
}

bool StandardShader::CanUseVelocityMeshShader(const Batch& batch, const char** rejectReason) const
{
	auto reject = [&](const char* reason)
		{
			if (rejectReason) *rejectReason = reason;
			return false;
		};
	if (rejectReason) *rejectReason = "OK";
	if (!IsMeshShaderEnabled()) return reject("disabled in ImGui");
	if (!m_velocityShader.CanUseMeshShader()) return reject("Velocity Mesh PSO is not ready");
	if (!batch.mesh || !batch.mesh->CanUseMeshShader()) return reject("meshlet buffer is not ready");
	if (batch.isSkinned && batch.boneIdx == UINT32_MAX) return reject("skinned velocity has no bone palette");
	if (batch.isTrail) return reject("trail velocity fallback");
	if (batch.forceRegularDraw) return reject("dynamic direct batch: regular indexed draw");
	if (!batch.mesh->ShouldUseMeshShader(batch.instanceNum, batch.selectedLod)) return reject("meshlet batch is too small for Velocity Mesh Shader");
	return true;
}

void StandardShader::DrawVelocityBatches(ID3D12GraphicsCommandList* cmd)
{
	// Mesh Shader 対象と従来描画対象を先に分け、PSO の往復を避ける。
	static std::vector<const Batch*> meshShaderBatches;
	static std::vector<const Batch*> regularBatches;
	meshShaderBatches.clear();
	regularBatches.clear();
	meshShaderBatches.reserve(m_batches.size());
	regularBatches.reserve(m_batches.size());

	for (const Batch& batch : m_batches)
	{
		if (!batch.mesh || batch.instanceNum == 0) continue;

		++m_velocityMeshShaderCandidateBatchesLastPass;
		AddMeshShaderCandidate(MeshShaderPass::Velocity);
		AddMeshShaderLodCandidate(MeshShaderPass::Velocity, *batch.mesh, batch.instanceNum, batch.selectedLod, batch.forcedLod,
			batch.shadowLodBias, batch.lodSwitchDistance, batch.lodHysteresis, batch.lodSelectionNote);
		m_velocityMeshShaderDiagnostics.candidateInstances += batch.instanceNum;

		const char* rejectReason = "OK";
		if (CanUseVelocityMeshShader(batch, &rejectReason))
		{
			++m_velocityMeshShaderEligibleBatchesLastPass;
			AddMeshShaderEligible(MeshShaderPass::Velocity);
			meshShaderBatches.push_back(&batch);
		}
		else
		{
			AddVelocityMeshShaderFallback(rejectReason);
			regularBatches.push_back(&batch);
		}
	}

	if (!meshShaderBatches.empty())
	{
#if ENGINECORE_HAS_MESH_SHADER_API
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList6> meshCmd;
		const bool meshCmdOk = SUCCEEDED(cmd->QueryInterface(IID_PPV_ARGS(meshCmd.ReleaseAndGetAddressOf())));
		m_meshShaderCommandList6AvailableLastFrame = m_meshShaderCommandList6AvailableLastFrame || meshCmdOk;
		if (meshCmdOk && m_velocityShader.BeginMesh(cmd))
		{
			for (const Batch* batch : meshShaderBatches)
			{
				BindBatchForDraw(cmd, *batch);
				if (batch->mesh->DrawMeshShader(meshCmd.Get(), batch->instanceNum, batch->selectedLod))
				{
					++m_velocityMeshShaderDispatchesLastPass;
					AddMeshShaderDispatchStats(MeshShaderPass::Velocity, *batch->mesh, batch->instanceNum, batch->selectedLod);
				}
				else
				{
					AddVelocityMeshShaderFallback("Velocity DispatchMesh call was rejected");
					regularBatches.push_back(batch);
				}
			}
		}
		else
		{
			AddVelocityMeshShaderFallback(meshCmdOk ? "Begin Velocity Mesh PSO failed" : "ID3D12GraphicsCommandList6 is not available");
			regularBatches.insert(regularBatches.end(), meshShaderBatches.begin(), meshShaderBatches.end());
		}
#else
		AddVelocityMeshShaderFallback("Mesh Shader API is not available in this build");
		regularBatches.insert(regularBatches.end(), meshShaderBatches.begin(), meshShaderBatches.end());
#endif
	}

	if (regularBatches.empty()) return;
	// Early-Z 指定の物（草）は裏面の三角形を持たないので、カリングなしの PSO でまとめて後から描く。
	bool hasTwoSided = false;
	m_velocityShader.Begin(cmd);
	for (const Batch* batch : regularBatches)
	{
		if (batch->earlyDepthOpaque) { hasTwoSided = true; continue; }
		DrawBatch(cmd, *batch);
	}
	if (!hasTwoSided) return;
	m_velocityShader.BeginTwoSided(cmd);
	for (const Batch* batch : regularBatches)
		if (batch->earlyDepthOpaque) DrawBatch(cmd, *batch);
}

void StandardShader::DrawMesh(const Mesh& mesh,
	const DirectX::XMFLOAT4X4& world,
	const DirectX::XMFLOAT4X4& prevWorld,
	const Material& mat)
{
	using namespace DirectX;
	if (!IsFiniteFloat4x4(world)) return;
	const XMFLOAT4X4& safePrevWorld = IsFiniteFloat4x4(prevWorld) ? prevWorld : world;

	PendingInstance inst{};
	ApplyCurrentMeshShaderLodSelection(inst);
	inst.mesh = &mesh;
	inst.partIndex = 0;
	XMStoreFloat4x4(&inst.world, XMMatrixTranspose(XMLoadFloat4x4(&world)));
	XMStoreFloat4x4(&inst.prevWorld, XMMatrixTranspose(XMLoadFloat4x4(&safePrevWorld)));
	if (!IsFiniteFloat4x4(inst.world) || !IsFiniteFloat4x4(inst.prevWorld)) return;

	inst.color = mat.GetBaseColorFactor();
	inst.texture = mat.GetBaseColorTexture();
	inst.normalTexture = mat.GetNormalTexture();
	inst.heightTexture = mat.GetHeightTexture();
	inst.metallicRoughnessTexture = mat.GetMetallicRoughnessTexture();
	inst.occlusionTexture = mat.GetOcclusionTexture();
	inst.emissiveTexture = mat.GetEmissiveTexture();
	FillMaterialParams(inst, mat);
	ApplyBaseTextureBrightness(inst);
	inst.emissive = AddBrightEmissive(inst.emissive);

	inst.isSkinned = false;
	inst.boneIdx = UINT32_MAX;
	inst.isBright = (m_brightScopeDepth > 0);
	inst.shadowReceiveStrength = m_currShadowReceiveStrength;
	inst.shadowSoftness = m_currShadowSoftness;
	inst.needsVelocity = ComputeNeedsVelocity(inst);
	if (m_currentPass == PassType::Velocity && !inst.needsVelocity) return;

	inst.pass = m_currentPass;
	SubmitPendingInstance(inst, [&](const PendingInstance& submitted)
		{
			DxrReflection::InstanceRef().RegisterInstance(&mesh, world, submitted.color, submitted.metallic, submitted.roughness,
				submitted.texture, mat.GetMetallicRoughnessTexture());
		});
}

// ============================================================================
// ModelData batch fast path
// ============================================================================
void StandardShader::DrawModelInstances(
	const ModelData& model,
	const DirectX::XMMATRIX& rootWorld,
	const DirectX::XMFLOAT4X4* localWorlds,
	uint32_t instanceCount,
	const DirectX::XMFLOAT4& color)
{
	DrawModelInstances(model, rootWorld, rootWorld, localWorlds, instanceCount, 0u, instanceCount, color, 0u);
}

void StandardShader::DrawModelInstances(
	const ModelData& model,
	const DirectX::XMMATRIX& rootWorld,
	const DirectX::XMMATRIX& prevRootWorld,
	const DirectX::XMFLOAT4X4* localWorlds,
	uint32_t instanceCount,
	const DirectX::XMFLOAT4& color)
{
	DrawModelInstances(model, rootWorld, prevRootWorld, localWorlds, instanceCount, 0u, instanceCount, color, 0u);
}

namespace
{
	// 大量配置のキャッシュ再構築用。件数が多い時だけ 512 件単位のジョブへ分ける
	// (各 pass / 各 range で細かくジョブを起動すると worker dispatch のスパイクになるため)。
	template <class Fn>
	void ForEachInstanceChunked(uint32_t count, Fn&& fn)
	{
		constexpr uint32_t kParallelThreshold = 512u;
		constexpr uint32_t kChunk = 512u;
		if (count < kParallelThreshold)
		{
			for (uint32_t i = 0; i < count; ++i) fn(i);
			return;
		}
		const uint32_t chunkCount = (count + kChunk - 1u) / kChunk;
		Concurrency::parallel_for<uint32_t>(0u, chunkCount,
			[&](uint32_t chunkIndex)
			{
				const uint32_t begin = chunkIndex * kChunk;
				const uint32_t end = std::min<uint32_t>(count, begin + kChunk);
				for (uint32_t i = begin; i < end; ++i) fn(i);
			});
	}
}

void StandardShader::DrawModelInstances(
	const ModelData& model,
	const DirectX::XMMATRIX& rootWorld,
	const DirectX::XMMATRIX& prevRootWorld,
	const DirectX::XMFLOAT4X4* localWorlds,
	uint32_t localWorldCount,
	uint32_t firstInstance,
	uint32_t instanceCount,
	const DirectX::XMFLOAT4& color,
	uint64_t placementRevision)
{
	using namespace DirectX;
	if (!localWorlds || localWorldCount == 0 || instanceCount == 0) return;
	if (firstInstance >= localWorldCount) return;
	if (!IsFiniteMatrix(rootWorld) || !IsFiniteMatrix(prevRootWorld) || !IsFiniteFloat4(color)) return;

	if (model.HasSkinnedMesh())
	{
		static bool s_warnedSkinnedBatch = false;
		if (!s_warnedSkinnedBatch)
		{
			Debug::Logger::Instance().Warn("StandardShader", "DrawModelInstances fast path skipped a skinned ModelData. Use normal ModelRenderer/ModelWork for animated characters.");
			s_warnedSkinnedBatch = true;
		}
		return;
	}

	const auto& meshParts = model.GetMeshParts();
	if (meshParts.empty()) return;

	static constexpr uint32_t kMaxBatchInstancesPerCall = 65535u;
	const uint32_t safeInstanceCount = std::min<uint32_t>(std::min<uint32_t>(instanceCount, localWorldCount - firstInstance), kMaxBatchInstancesPerCall);

	const ModelDataStaticCache& sc = UpdateModelDataNodeCache(model);

	DirectInstanceSource source{};
	source.model = &model;
	source.localWorlds = localWorlds;
	source.localWorldCount = localWorldCount;
	source.placementRevision = placementRevision;
	source.rootWorld = rootWorld;
	source.prevRootWorld = prevRootWorld;
	XMStoreFloat4x4(&source.rootWorldF, rootWorld);
	XMStoreFloat4x4(&source.prevRootWorldF, prevRootWorld);
	const bool rootMoved = std::memcmp(&source.rootWorldF, &source.prevRootWorldF, sizeof(XMFLOAT4X4)) != 0;

	const float modelRecvStrength = model.GetReceiveShadowStrength();
	const float modelRecvSoftness = model.GetReceiveShadowSoftness();

	for (size_t partIndex = 0; partIndex < meshParts.size(); ++partIndex)
	{
		const auto& part = meshParts[partIndex];
		if (part.skinned) continue;

		// パーツのノード行列 (今回と前回)。配置ごとの行列はキャッシュで掛け合わせる。
		XMMATRIX partLocal = XMMatrixIdentity();
		XMMATRIX prevPartLocal = XMMatrixIdentity();
		if (part.nodeIndex >= 0 && part.nodeIndex < static_cast<int>(sc.absWorld.size()))
		{
			partLocal = sc.absWorld[static_cast<size_t>(part.nodeIndex)];
			prevPartLocal = sc.hasPrevAbsWorld ? sc.prevAbsWorld[static_cast<size_t>(part.nodeIndex)] : partLocal;
		}
		DirectTransformCacheEntry& transformCache = UpdateDirectTransformCache(source, static_cast<uint32_t>(partIndex), partLocal, prevPartLocal);

		PendingInstance proto{};
		ApplyCurrentMeshShaderLodSelection(proto);
		proto.mesh = &part.mesh;
		proto.partIndex = static_cast<int>(partIndex);
		FillPartMaterial(proto, part, color);
		proto.isSkinned = false;
		proto.boneIdx = UINT32_MAX;
		proto.isBright = (m_brightScopeDepth > 0);
		proto.shadowReceiveStrength = m_currShadowReceiveStrength * modelRecvStrength;
		proto.shadowSoftness = m_currShadowSoftness * modelRecvSoftness;
		proto.pass = (m_currentPass == PassType::Shadow || m_currentPass == PassType::Velocity) ? m_currentPass : ResolvePassForMaterial(part.material, m_mode, false);
		ApplyMaterialTransparency(proto, part.material, m_currentPass);

		ApplyCurrentMeshDeform(proto);
		ApplyEditorOutlineOverride(proto);
		ApplyAuraOverride(proto);
		ApplyDissolveOverride(proto);
		proto.needsVelocity = IsCurrentDrawVelocityAllowed() && (rootMoved || CurrentMeshDeformNeedsVelocity());
		if (m_currentPass == PassType::Velocity && !proto.needsVelocity) continue;
		if (m_currentPass != PassType::Velocity && proto.needsVelocity) m_hasObjectVelocityCandidateThisFrame = true;
		TrackAnimatedDetailUv(proto);

		UpdateDirectObjectCache(transformCache, MakeDirectObjectTemplate(proto), localWorldCount);

		DirectBatch db{};
		db.batch = MakeDirectBatchState(proto);
		db.objectStart = static_cast<UINT>(m_directObjectData.size());
		db.objectCount = AppendDirectObjects(transformCache, firstInstance, safeInstanceCount);
		if (db.objectCount > 0) m_directBatches.push_back(db);
	}
}

StandardShader::DirectTransformCacheEntry& StandardShader::FindOrCreateDirectTransformCache(const DirectTransformCacheKey& key)
{
	if (const auto found = m_directTransformCacheLookup.find(key); found != m_directTransformCacheLookup.end())
	{
		if (found->second < m_directTransformCache.size())
			return m_directTransformCache[found->second];
	}

	// Scene再ロードやrerollで古いplacement pointerが蓄積し続けないよう上限を持つ。
	// lookupも同時に破棄し、古いdense indexを残さない。
	if (m_directTransformCache.size() >= 256u)
	{
		m_directTransformCache.clear();
		m_directTransformCacheLookup.clear();
	}

	const size_t index = m_directTransformCache.size();
	DirectTransformCacheEntry& entry = m_directTransformCache.emplace_back();
	entry.model = key.model;
	entry.localWorlds = key.localWorlds;
	entry.localWorldCount = key.localWorldCount;
	entry.partIndex = key.partIndex;
	m_directTransformCacheLookup.emplace(key, index);
	return entry;
}

// 配置ごとの最終ワールド行列 (今回/前回) をキャッシュする。配置・ルート・パーツ行列が前回と同じなら作り直さない。
StandardShader::DirectTransformCacheEntry& StandardShader::UpdateDirectTransformCache(
	const DirectInstanceSource& source, uint32_t partIndex, DirectX::FXMMATRIX partLocal, DirectX::CXMMATRIX prevPartLocal)
{
	using namespace DirectX;
	XMFLOAT4X4 partLocalF{};
	XMFLOAT4X4 prevPartLocalF{};
	XMStoreFloat4x4(&partLocalF, partLocal);
	XMStoreFloat4x4(&prevPartLocalF, prevPartLocal);

	DirectTransformCacheEntry& entry = FindOrCreateDirectTransformCache(
		DirectTransformCacheKey{ source.model, source.localWorlds, source.localWorldCount, partIndex });

	const bool cacheValid =
		entry.placementRevision == source.placementRevision &&
		entry.transforms.size() == source.localWorldCount &&
		std::memcmp(&entry.rootWorld, &source.rootWorldF, sizeof(XMFLOAT4X4)) == 0 &&
		std::memcmp(&entry.prevRootWorld, &source.prevRootWorldF, sizeof(XMFLOAT4X4)) == 0 &&
		std::memcmp(&entry.partLocal, &partLocalF, sizeof(XMFLOAT4X4)) == 0 &&
		std::memcmp(&entry.prevPartLocal, &prevPartLocalF, sizeof(XMFLOAT4X4)) == 0;
	if (cacheValid)
		return entry;

	entry.placementRevision = source.placementRevision;
	entry.rootWorld = source.rootWorldF;
	entry.prevRootWorld = source.prevRootWorldF;
	entry.partLocal = partLocalF;
	entry.prevPartLocal = prevPartLocalF;
	entry.transforms.resize(source.localWorldCount);

	const XMMATRIX rootWorld = source.rootWorld;
	const XMMATRIX prevRootWorld = source.prevRootWorld;
	const XMMATRIX part = partLocal;
	const XMMATRIX prevPart = prevPartLocal;
	ForEachInstanceChunked(source.localWorldCount, [&](uint32_t i)
		{
			DirectTransformPair& pair = entry.transforms[i];
			pair.valid = false;
			const XMMATRIX instLocal = XMLoadFloat4x4(&source.localWorlds[i]);
			if (!IsFiniteMatrix(instLocal)) return;
			const XMMATRIX finalW = part * instLocal * rootWorld;
			const XMMATRIX finalPW = prevPart * instLocal * prevRootWorld;
			if (!IsFiniteMatrix(finalW) || !IsFiniteMatrix(finalPW)) return;
			XMStoreFloat4x4(&pair.world, XMMatrixTranspose(finalW));
			XMStoreFloat4x4(&pair.prevWorld, XMMatrixTranspose(finalPW));
			pair.valid = true;
		});

	entry.allTransformsValid = std::all_of(entry.transforms.begin(), entry.transforms.end(),
		[](const DirectTransformPair& pair) { return pair.valid; });
	++entry.transformBuildSerial;
	if (entry.transformBuildSerial == 0u) entry.transformBuildSerial = 1u;
	return entry;
}

StandardShader::Batch StandardShader::MakeDirectBatchState(const PendingInstance& proto)
{
	Batch b{};
	b.mesh = proto.mesh;
	b.texture = proto.texture;
	b.normalTexture = proto.normalTexture;
	b.heightTexture = proto.heightTexture;
	b.metallicRoughnessTexture = proto.metallicRoughnessTexture;
	b.occlusionTexture = proto.occlusionTexture;
	b.emissiveTexture = proto.emissiveTexture;
	b.useParallaxOcclusion = proto.useParallaxOcclusion;
	b.pomHeightScale = proto.pomHeightScale;
	b.pomMinLayers = proto.pomMinLayers;
	b.pomMaxLayers = proto.pomMaxLayers;
	b.pomMaxTexCoordOffset = proto.pomMaxTexCoordOffset;
	b.normalMapStrength = proto.normalMapStrength;
	b.isBright = proto.isBright;
	b.skipContactShadowDepthPrepass = proto.skipContactShadowDepthPrepass;
	// Direct Batch もObjectDataをbaseIndex付きで連続パックしているため、静的BatchはMesh Shaderへ送れる。
	// g_ObjectBaseIndex + g_InstanceDispatchBase でrange分割後も正しいObjectDataを参照する。
	// 変形BatchやVelocity整合が必要なBatchだけは従来Indexed Drawへ残す。
	b.forceRegularDraw = (proto.meshDeform0.x > 0.5f) || proto.skipContactShadowDepthPrepass || proto.needsVelocity;
	b.pass = proto.pass;
	b.selectedLod = proto.selectedLod;
	b.forcedLod = proto.forcedLod;
	b.shadowLodBias = proto.shadowLodBias;
	b.lodSwitchDistance[0] = proto.lodSwitchDistance[0];
	b.lodSwitchDistance[1] = proto.lodSwitchDistance[1];
	b.lodSwitchDistance[2] = proto.lodSwitchDistance[2];
	b.lodHysteresis = proto.lodHysteresis;
	b.lodSelectionNote = proto.lodSelectionNote;
	return b;
}

// 配置ごとに変わらない ObjectData (材質・変形・演出)。行列だけを配置ごとに差し込む。
StandardShader::ObjectDataGPU StandardShader::MakeDirectObjectTemplate(const PendingInstance& proto) const
{
	using namespace DirectX;
	// キャッシュの一致判定を memcmp で行うため、パディングまで 0 で埋めてから詰める。
	ObjectDataGPU obj;
	std::memset(&obj, 0, sizeof(obj));
	obj.color = proto.color;
	obj.emissive = proto.emissive;
	obj.metallic = proto.metallic;
	obj.roughness = proto.roughness;
	obj.pbrExtra0 = XMFLOAT4(proto.ior, proto.specularStrength, proto.aoStrength, proto.clearcoat);
	obj.pbrExtra1 = XMFLOAT4(proto.transmission, proto.waterOpacity, proto.waterTintStrength, proto.waterMaterialMask);
	obj.meshDeform0 = proto.meshDeform0;
	obj.meshDeform1 = proto.meshDeform1;
	obj.meshDeform2 = proto.meshDeform2;
	obj.meshDeform3 = proto.meshDeform3;
	obj.meshDeform4 = proto.meshDeform4;
	obj.meshDeform5 = proto.meshDeform5;
	// 軸フェード・オーラ・ディゾルブ。ここを積み忘れると、この経路のモデルだけ演出が効かない。
	obj.axisFade = proto.axisFade;
	obj.axisFadeExtra = proto.axisFadeExtra;
	obj.aura0 = proto.aura0;
	obj.aura1 = proto.aura1;
	obj.aura2 = proto.aura2;
	obj.aura3 = proto.aura3;
	obj.dissolve0 = proto.dissolve0;
	obj.dissolve1 = proto.dissolve1;
	obj.dissolve2 = proto.dissolve2;
	obj.useTexture = proto.useTexture ? (proto.alphaBlend ? 2u : 1u) : 0u;
	obj.isSkinned = 0u;
	obj.useNormalMap = (proto.normalTexture != nullptr && proto.normalMapStrength > 1.0e-4f) ? 1u : 0u;
	obj.useHeightMap = (proto.useParallaxOcclusion && proto.heightTexture != nullptr && proto.pomHeightScale > 1.0e-5f) ? 1u : 0u;
	obj.pomHeightScale = proto.pomHeightScale;
	obj.pomMinLayers = proto.pomMinLayers;
	obj.pomMaxLayers = proto.pomMaxLayers;
	obj.pomMaxTexCoordOffset = proto.pomMaxTexCoordOffset;
	obj.normalMapStrength = proto.normalMapStrength;
	obj.detailUvMode = proto.detailUvMode;
	obj.detailUvClampToEdge = proto.detailUvClampToEdge ? 1u : 0u;
	obj.textureUvTransform = XMFLOAT4(proto.textureUvScale.x, proto.textureUvScale.y, proto.textureUvOffset.x, proto.textureUvOffset.y);
	obj.textureUvFlags = PackTextureUvFlags(proto.textureUvRotationRad, proto.textureUvFlipX, proto.textureUvFlipY, proto.textureUvRepeatEnabled, proto.textureUvRepeatX, proto.textureUvRepeatY);
	obj.detailUvTransform = XMFLOAT4(proto.detailUvScale.x, proto.detailUvScale.y, proto.detailUvOffset.x, proto.detailUvOffset.y);
	// 時刻はスクロールする時だけ入れる。静止したテンプレートは毎フレーム同じになり、キャッシュが効く。
	const bool animatedDetailUv =
		std::fabs(proto.detailUvScrollSpeed.x) > 1.0e-6f ||
		std::fabs(proto.detailUvScrollSpeed.y) > 1.0e-6f;
	obj.detailUvAnimation = XMFLOAT4(proto.detailUvScrollSpeed.x, proto.detailUvScrollSpeed.y,
		animatedDetailUv ? m_detailTextureTimeSec : 0.0f, 0.0f);
	obj.useMetallicRoughnessMap = (proto.metallicRoughnessTexture != nullptr) ? 1u : 0u;
	obj.useOcclusionMap = (proto.occlusionTexture != nullptr) ? 1u : 0u;
	obj.useEmissiveMap = (proto.emissiveTexture != nullptr) ? 1u : 0u;
	obj.shadowReceiveStrength = proto.shadowReceiveStrength;
	obj.shadowSoftness = proto.shadowSoftness;
	return obj;
}

// 配置ごとの完成した ObjectData をキャッシュする。テンプレートか行列が変わった時だけ作り直す。
void StandardShader::UpdateDirectObjectCache(DirectTransformCacheEntry& cache, const ObjectDataGPU& objectTemplate, uint32_t localWorldCount)
{
	const bool objectCacheValid =
		cache.hasObjectTemplate &&
		cache.objectDataTransformBuildSerial == cache.transformBuildSerial &&
		cache.objectData.size() == localWorldCount &&
		std::memcmp(&cache.objectTemplate, &objectTemplate, sizeof(ObjectDataGPU)) == 0;
	if (objectCacheValid)
		return;

	cache.objectTemplate = objectTemplate;
	cache.hasObjectTemplate = true;
	cache.objectData.resize(localWorldCount);
	ForEachInstanceChunked(localWorldCount, [&](uint32_t i)
		{
			ObjectDataGPU& obj = cache.objectData[i];
			obj = objectTemplate;
			const DirectTransformPair& pair = cache.transforms[i];
			if (pair.valid)
			{
				obj.world = pair.world;
				obj.prevWorld = pair.prevWorld;
			}
		});
	cache.objectDataTransformBuildSerial = cache.transformBuildSerial;
}

// キャッシュから [firstInstance, firstInstance + count) の ObjectData を描画待ちへ積む。行列が壊れた配置は飛ばす。
uint32_t StandardShader::AppendDirectObjects(const DirectTransformCacheEntry& cache, uint32_t firstInstance, uint32_t count)
{
	const size_t writeStart = m_directObjectData.size();
	const size_t directNeeded = writeStart + count;
	if (m_directObjectData.capacity() < directNeeded)
	{
		const size_t grown = (std::max)(directNeeded, (std::max)(m_directObjectData.capacity() * 2u, m_reserveHintDirectObjectData));
		m_directObjectData.reserve(grown);
	}

	if (cache.allTransformsValid)
	{
		const auto firstObject = cache.objectData.begin() + static_cast<std::ptrdiff_t>(firstInstance);
		m_directObjectData.insert(m_directObjectData.end(), firstObject, firstObject + static_cast<std::ptrdiff_t>(count));
		return count;
	}

	uint32_t written = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint32_t objectIndex = firstInstance + i;
		if (!cache.transforms[objectIndex].valid) continue;
		m_directObjectData.push_back(cache.objectData[objectIndex]);
		++written;
	}
	return written;
}

bool StandardShader::ReloadPipelines()
{
	ID3D12Device* dev = Dx12Device::Instance().GetDevice();
	if (!dev) return false;
	if (!m_rootSignature) return true; // まだ Init されていない
	// ルートシグネチャ・定数バッファ・シャドウマップ等はそのまま。各パスの PSO だけを作り直す。
	const bool skybox = InitSkyboxPipeline(dev);
	InitSkyBodyPipelines(dev);
	const bool passes = InitShaderPipelines(dev);
	const bool velocity = m_velocityShader.Init(dev, m_rootSignature.Get());
	return skybox && passes && velocity;
}
