#include "Framework/Graphics/RayTracing/DxrSceneRegistration.h"

#include "Framework/Graphics/RayTracing/DxrReflection.h"
#include "Framework/Core/FiniteMath.h"
#include "Framework/Graphics/Lighting/IblBaker.h"
#include "Framework/Graphics/Lighting/HdriLoader.h"

using namespace FiniteMath;

namespace DxrSceneRegistration
{
	namespace
	{
	DirectX::XMFLOAT4 MulColor(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b)
	{
		return DirectX::XMFLOAT4(a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w);
	}
	}

	const Texture* SelectDxrBaseColorTexture(const ModelData::MeshPart& part)
	{
		if (part.material.HasBaseColorTexture() && part.material.GetBaseColorTexture())
			return part.material.GetBaseColorTexture();
		if (part.texture.GetSrvGpuHandle().ptr != 0)
			return &part.texture;
		return nullptr;
	}
	const Texture* SelectDxrMetallicRoughnessTexture(const ModelData::MeshPart& part)
	{
		if (part.material.GetMetallicRoughnessTexture() && part.material.GetMetallicRoughnessTexture()->GetSrvGpuHandle().ptr != 0)
			return part.material.GetMetallicRoughnessTexture();
		if (part.metallicRoughnessTexture.GetSrvGpuHandle().ptr != 0)
			return &part.metallicRoughnessTexture;
		return nullptr;
	}
	namespace
	{

	DirectX::XMMATRIX ResolveModelDataNodeAbs(
		const std::vector<ModelData::Node>& nodes,
		int nodeIndex,
		std::vector<uint8_t>& state,
		std::vector<DirectX::XMMATRIX>& cache)
	{
		using namespace DirectX;
		if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes.size()))
			return XMMatrixIdentity();

		size_t idx = static_cast<size_t>(nodeIndex);
		if (state[idx] == 2) return IsFiniteMatrix(cache[idx]) ? cache[idx] : XMMatrixIdentity();
		if (state[idx] == 1) return XMMatrixIdentity(); // 循環参照防止。

		state[idx] = 1;
		XMMATRIX parent = ResolveModelDataNodeAbs(nodes, nodes[idx].parent, state, cache);
		if (!IsFiniteMatrix(parent)) parent = XMMatrixIdentity();
		XMMATRIX local = XMLoadFloat4x4(&nodes[idx].world);
		if (!IsFiniteMatrix(local)) local = XMMatrixIdentity();
		XMMATRIX resolved = local * parent;
		cache[idx] = IsFiniteMatrix(resolved) ? resolved : XMMatrixIdentity();
		state[idx] = 2;
		return cache[idx];
	}

	void RegisterModelWorkForDxrReflection(const ModelWork& model, const DirectX::XMMATRIX& rootWorld, const DirectX::XMFLOAT4& color)
	{
		using namespace DirectX;
		if (!IsFiniteMatrix(rootWorld) || !IsFiniteFloat4(color)) return;
		const auto& parts = model.GetMeshParts();
		const auto& meshWorlds = model.GetMeshWorlds();
		const auto& skinMatrices = model.GetSkinMatrices();
		const size_t count = (std::min)(parts.size(), meshWorlds.size());
		for (size_t i = 0; i < count; ++i)
		{
			const auto& part = parts[i];
			XMMATRIX localW = XMLoadFloat4x4(&meshWorlds[i]);
			if (!IsFiniteMatrix(localW)) continue;
			XMMATRIX finalW = localW * rootWorld;
			if (!IsFiniteMatrix(finalW)) continue;
			XMFLOAT4 finalColor = MulColor(part.material.GetBaseColorFactor(), color);
			if (!IsFiniteFloat4(finalColor)) continue;
			if (part.skinned && !skinMatrices.empty())
			{
				DxrReflection::InstanceRef().RegisterSkinnedInstance(&part.mesh, finalW, finalColor, part.material.GetMetallic(), part.material.GetRoughness(), skinMatrices, SelectDxrBaseColorTexture(part), SelectDxrMetallicRoughnessTexture(part));
			}
			else
			{
				DxrReflection::InstanceRef().RegisterInstance(&part.mesh, finalW, finalColor, part.material.GetMetallic(), part.material.GetRoughness(), SelectDxrBaseColorTexture(part), SelectDxrMetallicRoughnessTexture(part));
			}
		}
	}
	}

	DirectX::XMMATRIX ResolveInverseSkinnedMeshWorld(
		int skinIndex,
		const std::vector<ModelData::MeshPart>& parts,
		const std::vector<DirectX::XMMATRIX>& absWorld)
	{
		using namespace DirectX;

		XMMATRIX meshWorld = XMMatrixIdentity();
		for (const auto& part : parts)
		{
			if (!part.skinned) continue;
			if (part.skinIndex != skinIndex) continue;
			if (part.nodeIndex < 0 || part.nodeIndex >= static_cast<int>(absWorld.size())) continue;

			meshWorld = absWorld[static_cast<size_t>(part.nodeIndex)];
			break;
		}

		if (!IsFiniteMatrix(meshWorld)) return XMMatrixIdentity();
		XMVECTOR det = XMVectorZero();
		XMMATRIX inv = XMMatrixInverse(&det, meshWorld);
		const float detValue = XMVectorGetX(det);
		if (!std::isfinite(detValue) || std::fabs(detValue) < 1.0e-8f || !IsFiniteMatrix(inv))
			return XMMatrixIdentity();
		return inv;
	}
	std::vector<DirectX::XMFLOAT4X4> BuildModelDataSkinMatricesForDxr(
		const ModelData& model,
		const std::vector<DirectX::XMMATRIX>& absWorld)
	{
		using namespace DirectX;
		std::vector<XMFLOAT4X4> result;

		if (!model.HasSkinnedMesh())
			return result;

		const auto& skins = model.GetSkins();
		const auto& parts = model.GetMeshParts();
		size_t totalJointCount = 0;
		for (const auto& skin : skins)
			totalJointCount += skin.joints.size();

		result.reserve(totalJointCount);
		for (size_t skinIndex = 0; skinIndex < skins.size(); ++skinIndex)
		{
			const auto& skin = skins[skinIndex];
			const XMMATRIX inverseMeshWorld = ResolveInverseSkinnedMeshWorld(
				static_cast<int>(skinIndex), parts, absWorld);

			for (const auto& joint : skin.joints)
			{
				XMMATRIX jointWorld = XMMatrixIdentity();
				if (joint.nodeIndex >= 0 && joint.nodeIndex < static_cast<int>(absWorld.size()))
					jointWorld = absWorld[static_cast<size_t>(joint.nodeIndex)];
				if (!IsFiniteMatrix(jointWorld)) jointWorld = XMMatrixIdentity();

				XMMATRIX invBind = XMLoadFloat4x4(&joint.inverseBind);
				if (!IsFiniteMatrix(invBind)) invBind = XMMatrixIdentity();
				XMMATRIX skinMatrix = invBind * jointWorld * inverseMeshWorld;
				if (!IsFiniteMatrix(skinMatrix)) skinMatrix = XMMatrixIdentity();

				XMFLOAT4X4 out{};
				XMStoreFloat4x4(&out, skinMatrix);
				result.push_back(out);
			}
		}

		return result;
	}
	namespace
	{

	void RegisterModelDataForDxrReflection(const ModelData& model, const DirectX::XMMATRIX& rootWorld, const DirectX::XMFLOAT4& color)
	{
		using namespace DirectX;
		if (!IsFiniteMatrix(rootWorld) || !IsFiniteFloat4(color)) return;
		const auto& parts = model.GetMeshParts();
		const auto& nodes = model.GetNodes();
		std::vector<XMMATRIX> absCache(nodes.size(), XMMatrixIdentity());
		std::vector<uint8_t> state(nodes.size(), 0);

		// ModelData は静的モデルや停止中のモデルで使われる。これらも
		// スキニング対象になり得るが、ラスタライズ側は
		// ModelDataノードから静的paletteを作るため、DXR側も同じpaletteを使う必要がある。
		for (size_t n = 0; n < nodes.size(); ++n)
			ResolveModelDataNodeAbs(nodes, static_cast<int>(n), state, absCache);

		const std::vector<XMFLOAT4X4> staticSkinMatrices = BuildModelDataSkinMatricesForDxr(model, absCache);

		for (const auto& part : parts)
		{
			XMMATRIX localW = XMMatrixIdentity();
			if (part.nodeIndex >= 0 && part.nodeIndex < static_cast<int>(absCache.size()))
				localW = absCache[static_cast<size_t>(part.nodeIndex)];

			if (!IsFiniteMatrix(localW)) continue;
			XMMATRIX finalW = localW * rootWorld;
			if (!IsFiniteMatrix(finalW)) continue;
			XMFLOAT4 finalColor = MulColor(part.material.GetBaseColorFactor(), color);
			if (!IsFiniteFloat4(finalColor)) continue;

			if (part.skinned && !staticSkinMatrices.empty())
			{
				DxrReflection::InstanceRef().RegisterSkinnedInstance(&part.mesh, finalW, finalColor, part.material.GetMetallic(), part.material.GetRoughness(), staticSkinMatrices, SelectDxrBaseColorTexture(part), SelectDxrMetallicRoughnessTexture(part));
			}
			else
			{
				DxrReflection::InstanceRef().RegisterInstance(&part.mesh, finalW, finalColor, part.material.GetMetallic(), part.material.GetRoughness(), SelectDxrBaseColorTexture(part), SelectDxrMetallicRoughnessTexture(part));
			}
		}
	}
	}
}
