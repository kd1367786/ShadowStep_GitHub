#pragma once

#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "Framework/Graphics/Geometry/Model.h"

// メッシュの三角形に対するレイ判定。エディタのピッキングと、描画側のシースルー判定で共有する。
// Mesh は CPU 側にも頂点/インデックスを持っているので、境界球ではなく見た目どおりの形で当たりを取れる。
namespace ModelRaycast
{
	inline bool IsFiniteMatrix(DirectX::FXMMATRIX m)
	{
		DirectX::XMFLOAT4X4 f{};
		DirectX::XMStoreFloat4x4(&f, m);
		const float* p = &f._11;
		for (int i = 0; i < 16; ++i)
		{
			if (!std::isfinite(p[i])) return false;
		}
		return true;
	}

	inline float MaxScale(DirectX::FXMMATRIX m)
	{
		using namespace DirectX;
		const float sx = XMVectorGetX(XMVector3Length(XMVectorSetW(m.r[0], 0.0f)));
		const float sy = XMVectorGetX(XMVector3Length(XMVectorSetW(m.r[1], 0.0f)));
		const float sz = XMVectorGetX(XMVector3Length(XMVectorSetW(m.r[2], 0.0f)));
		const float s = (std::max)(sx, (std::max)(sy, sz));
		return (std::isfinite(s) && s > 1.0e-6f) ? s : 1.0f;
	}

	inline bool IntersectSphere(
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		DirectX::FXMVECTOR center,
		float radius,
		float& outDistance)
	{
		using namespace DirectX;
		if (!std::isfinite(radius) || radius <= 1.0e-6f) return false;

		const XMVECTOR m = XMVectorSubtract(rayOrigin, center);
		const float a = XMVectorGetX(XMVector3Dot(rayDirection, rayDirection));
		if (!std::isfinite(a) || a <= 1.0e-12f) return false;
		const float b = XMVectorGetX(XMVector3Dot(m, rayDirection));
		const float c = XMVectorGetX(XMVector3Dot(m, m)) - radius * radius;
		const float disc = b * b - a * c;
		if (!std::isfinite(disc) || disc < 0.0f) return false;

		float t = (-b - std::sqrt(disc)) / a;
		if (t < 0.0f) t = (-b + std::sqrt(disc)) / a;
		if (!std::isfinite(t) || t < 0.0f) return false;
		outDistance = t;
		return true;
	}

	inline bool IntersectTriangle(
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		DirectX::FXMVECTOR v0,
		DirectX::GXMVECTOR v1,
		DirectX::HXMVECTOR v2,
		float& outDistance)
	{
		using namespace DirectX;
		constexpr float kEpsilon = 1.0e-7f;

		const XMVECTOR e1 = XMVectorSubtract(v1, v0);
		const XMVECTOR e2 = XMVectorSubtract(v2, v0);
		const XMVECTOR p = XMVector3Cross(rayDirection, e2);
		const float det = XMVectorGetX(XMVector3Dot(e1, p));
		if (!std::isfinite(det) || std::fabs(det) < kEpsilon) return false;

		const float invDet = 1.0f / det;
		const XMVECTOR tvec = XMVectorSubtract(rayOrigin, v0);
		const float u = XMVectorGetX(XMVector3Dot(tvec, p)) * invDet;
		if (u < 0.0f || u > 1.0f) return false;

		const XMVECTOR q = XMVector3Cross(tvec, e1);
		const float v = XMVectorGetX(XMVector3Dot(rayDirection, q)) * invDet;
		if (v < 0.0f || u + v > 1.0f) return false;

		const float t = XMVectorGetX(XMVector3Dot(e2, q)) * invDet;
		if (!std::isfinite(t) || t < 0.0f) return false;
		outDistance = t;
		return true;
	}

	inline bool RaycastBounds(
		const ModelData& model,
		DirectX::FXMMATRIX rootWorld,
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		float radiusScale,
		float& outDistance)
	{
		using namespace DirectX;
		if (!model.HasBounds() || !IsFiniteMatrix(rootWorld)) return false;
		const XMFLOAT3& c = model.GetBoundsCenter();
		const XMVECTOR center = XMVector3TransformCoord(XMLoadFloat3(&c), rootWorld);
		const float radius = (std::max)(0.01f, model.GetBoundsRadius()) * MaxScale(rootWorld) * (std::max)(0.01f, radiusScale);
		return IntersectSphere(rayOrigin, rayDirection, center, radius, outDistance);
	}

	inline DirectX::XMMATRIX ResolveNodeAbsolute(
		const std::vector<ModelData::Node>& nodes,
		int nodeIndex,
		std::vector<uint8_t>& state,
		std::vector<DirectX::XMMATRIX>& cache)
	{
		using namespace DirectX;
		if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes.size())) return XMMatrixIdentity();
		const size_t i = static_cast<size_t>(nodeIndex);
		if (state[i] == 2) return cache[i];
		if (state[i] == 1) return XMMatrixIdentity();

		state[i] = 1;
		XMMATRIX parent = ResolveNodeAbsolute(nodes, nodes[i].parent, state, cache);
		XMMATRIX local = XMLoadFloat4x4(&nodes[i].world);
		if (!IsFiniteMatrix(local)) local = XMMatrixIdentity();
		if (!IsFiniteMatrix(parent)) parent = XMMatrixIdentity();
		XMMATRIX absolute = local * parent;
		if (!IsFiniteMatrix(absolute)) absolute = XMMatrixIdentity();
		cache[i] = absolute;
		state[i] = 2;
		return absolute;
	}

	inline DirectX::XMMATRIX ResolveInverseSkinnedMeshWorld(
		int skinIndex,
		const std::vector<ModelData::MeshPart>& parts,
		const std::vector<DirectX::XMMATRIX>& absWorld)
	{
		using namespace DirectX;
		XMMATRIX meshWorld = XMMatrixIdentity();
		for (const auto& part : parts)
		{
			if (!part.skinned || part.skinIndex != skinIndex) continue;
			if (part.nodeIndex < 0 || part.nodeIndex >= static_cast<int>(absWorld.size())) continue;
			meshWorld = absWorld[static_cast<size_t>(part.nodeIndex)];
			break;
		}

		if (!IsFiniteMatrix(meshWorld)) return XMMatrixIdentity();
		XMVECTOR determinant = XMVectorZero();
		XMMATRIX inverse = XMMatrixInverse(&determinant, meshWorld);
		const float det = XMVectorGetX(determinant);
		if (!std::isfinite(det) || std::fabs(det) < 1.0e-8f || !IsFiniteMatrix(inverse))
			return XMMatrixIdentity();
		return inverse;
	}

	inline std::vector<DirectX::XMFLOAT4X4> BuildStaticSkinPalette(
		const ModelData& model,
		const std::vector<DirectX::XMMATRIX>& absWorld)
	{
		using namespace DirectX;
		std::vector<XMFLOAT4X4> palette;
		if (!model.HasSkinnedMesh()) return palette;

		const auto& skins = model.GetSkins();
		const auto& parts = model.GetMeshParts();
		size_t jointCount = 0;
		for (const auto& skin : skins) jointCount += skin.joints.size();
		palette.reserve(jointCount);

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

				XMMATRIX inverseBind = XMLoadFloat4x4(&joint.inverseBind);
				if (!IsFiniteMatrix(inverseBind)) inverseBind = XMMatrixIdentity();
				XMMATRIX skinMatrix = inverseBind * jointWorld * inverseMeshWorld;
				if (!IsFiniteMatrix(skinMatrix)) skinMatrix = XMMatrixIdentity();

				XMFLOAT4X4 f{};
				XMStoreFloat4x4(&f, skinMatrix);
				palette.push_back(f);
			}
		}
		return palette;
	}

	inline DirectX::XMVECTOR SkinPosition(
		const SimpleVertex& vertex,
		const std::vector<DirectX::XMFLOAT4X4>& palette)
	{
		using namespace DirectX;
		const XMVECTOR source = XMLoadFloat3(&vertex.position);
		if (palette.empty()) return source;

		const uint32_t indices[4] = {
			vertex.boneIndex.x, vertex.boneIndex.y, vertex.boneIndex.z, vertex.boneIndex.w
		};
		const float weights[4] = {
			vertex.boneWeight.x, vertex.boneWeight.y, vertex.boneWeight.z, vertex.boneWeight.w
		};

		XMVECTOR result = XMVectorZero();
		float validWeight = 0.0f;
		for (int i = 0; i < 4; ++i)
		{
			const float weight = weights[i];
			if (!std::isfinite(weight) || weight <= 0.0f) continue;
			const size_t joint = static_cast<size_t>(indices[i]);
			if (joint >= palette.size()) continue;
			const XMMATRIX skin = XMLoadFloat4x4(&palette[joint]);
			result = XMVectorAdd(result, XMVectorScale(XMVector3TransformCoord(source, skin), weight));
			validWeight += weight;
		}
		return validWeight > 1.0e-6f ? result : source;
	}

	inline bool RaycastMesh(
		const Mesh& mesh,
		bool skinned,
		const std::vector<DirectX::XMFLOAT4X4>& skinPalette,
		DirectX::FXMMATRIX partWorld,
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		float& inOutDistance)
	{
		using namespace DirectX;
		if (!mesh.HasCpuData() || !IsFiniteMatrix(partWorld)) return false;

		XMVECTOR determinant = XMVectorZero();
		const XMMATRIX inverseWorld = XMMatrixInverse(&determinant, partWorld);
		const float det = XMVectorGetX(determinant);
		if (!std::isfinite(det) || std::fabs(det) < 1.0e-10f || !IsFiniteMatrix(inverseWorld)) return false;

		// Do not normalize the transformed direction. With the affine inverse the
		// triangle t remains the same parameter as the original normalized world ray.
		const XMVECTOR localOrigin = XMVector3TransformCoord(rayOrigin, inverseWorld);
		const XMVECTOR localDirection = XMVector3TransformNormal(rayDirection, inverseWorld);
		const float dirLenSq = XMVectorGetX(XMVector3LengthSq(localDirection));
		if (!std::isfinite(dirLenSq) || dirLenSq <= 1.0e-12f) return false;

		const auto& vertices = mesh.GetCpuVertices();
		const auto& indices = mesh.GetCpuIndices();
		bool hit = false;

		std::vector<XMFLOAT3> skinnedPositions;
		if (skinned && !skinPalette.empty())
		{
			skinnedPositions.resize(vertices.size());
			for (size_t i = 0; i < vertices.size(); ++i)
				XMStoreFloat3(&skinnedPositions[i], SkinPosition(vertices[i], skinPalette));
		}

		auto loadPosition = [&](uint32_t index) -> XMVECTOR
		{
			if (!skinnedPositions.empty()) return XMLoadFloat3(&skinnedPositions[index]);
			return XMLoadFloat3(&vertices[index].position);
		};

		const size_t triangleIndexCount = indices.size() - (indices.size() % 3u);
		for (size_t i = 0; i < triangleIndexCount; i += 3)
		{
			const uint32_t i0 = indices[i + 0];
			const uint32_t i1 = indices[i + 1];
			const uint32_t i2 = indices[i + 2];
			if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) continue;

			float t = 0.0f;
			if (IntersectTriangle(localOrigin, localDirection,
				loadPosition(i0), loadPosition(i1), loadPosition(i2), t) && t < inOutDistance)
			{
				inOutDistance = t;
				hit = true;
			}
		}
		return hit;
	}

	inline bool RaycastModelDataImpl(
		const ModelData& model,
		DirectX::FXMMATRIX rootWorld,
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		float& outDistance,
		bool useModelBoundsBroadPhase)
	{
		using namespace DirectX;
		if (!IsFiniteMatrix(rootWorld)) return false;

		// ModelData::GetBounds* is built from raw mesh vertices. Some glTF files keep
		// their visible mesh offset in a node transform, so those legacy model bounds
		// do not always cover the actually drawn node-transformed geometry. Callers
		// that already have an accurate broad phase can skip this legacy reject.
		if (useModelBoundsBroadPhase)
		{
			float broadDistance = 0.0f;
			if (model.HasBounds() && !model.HasSkinnedMesh() &&
				!RaycastBounds(model, rootWorld, rayOrigin, rayDirection, 1.02f, broadDistance))
				return false;
		}

		const auto& nodes = model.GetNodes();
		const auto& parts = model.GetMeshParts();
		std::vector<XMMATRIX> absWorld(nodes.size(), XMMatrixIdentity());
		std::vector<uint8_t> state(nodes.size(), 0);
		for (size_t i = 0; i < nodes.size(); ++i)
			ResolveNodeAbsolute(nodes, static_cast<int>(i), state, absWorld);

		const std::vector<XMFLOAT4X4> skinPalette = BuildStaticSkinPalette(model, absWorld);
		float best = std::numeric_limits<float>::max();
		bool hit = false;

		for (const auto& part : parts)
		{
			XMMATRIX localWorld = XMMatrixIdentity();
			if (part.nodeIndex >= 0 && part.nodeIndex < static_cast<int>(absWorld.size()))
				localWorld = absWorld[static_cast<size_t>(part.nodeIndex)];
			const XMMATRIX partWorld = localWorld * rootWorld;
			if (RaycastMesh(part.mesh, part.skinned, skinPalette, partWorld, rayOrigin, rayDirection, best))
				hit = true;
		}

		if (hit) outDistance = best;
		return hit;
	}

	inline bool Raycast(
		const ModelData& model,
		DirectX::FXMMATRIX rootWorld,
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		float& outDistance)
	{
		return RaycastModelDataImpl(model, rootWorld, rayOrigin, rayDirection, outDistance, true);
	}

	inline bool RaycastExact(
		const ModelData& model,
		DirectX::FXMMATRIX rootWorld,
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		float& outDistance)
	{
		return RaycastModelDataImpl(model, rootWorld, rayOrigin, rayDirection, outDistance, false);
	}

	inline bool Raycast(
		const ModelWork& model,
		DirectX::FXMMATRIX rootWorld,
		DirectX::FXMVECTOR rayOrigin,
		DirectX::FXMVECTOR rayDirection,
		float& outDistance)
	{
		using namespace DirectX;
		if (!IsFiniteMatrix(rootWorld)) return false;

		const auto& parts = model.GetMeshParts();
		const auto& meshWorlds = model.GetMeshWorlds();
		const auto& skinPalette = model.GetSkinMatrices();
		const size_t count = (std::min)(parts.size(), meshWorlds.size());
		float best = std::numeric_limits<float>::max();
		bool hit = false;

		for (size_t i = 0; i < count; ++i)
		{
			XMMATRIX localWorld = XMLoadFloat4x4(&meshWorlds[i]);
			if (!IsFiniteMatrix(localWorld)) continue;
			const XMMATRIX partWorld = localWorld * rootWorld;
			if (RaycastMesh(parts[i].mesh, parts[i].skinned, skinPalette,
				partWorld, rayOrigin, rayDirection, best))
			{
				hit = true;
			}
		}

		if (hit) outDistance = best;
		return hit;
	}
}
