#pragma once

// 描画したモデルをDXR反射用TLASへ登録する補助（静的/スキンメッシュ対応）。

#include <DirectXMath.h>
#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Core/FiniteMath.h"

namespace DxrSceneRegistration
{
	const Texture* SelectDxrBaseColorTexture(const ModelData::MeshPart& part);


	const Texture* SelectDxrMetallicRoughnessTexture(const ModelData::MeshPart& part);


	DirectX::XMMATRIX ResolveInverseSkinnedMeshWorld(
		int skinIndex,
		const std::vector<ModelData::MeshPart>& parts,
		const std::vector<DirectX::XMMATRIX>& absWorld);


	std::vector<DirectX::XMFLOAT4X4> BuildModelDataSkinMatricesForDxr(
		const ModelData& model,
		const std::vector<DirectX::XMMATRIX>& absWorld);

}
