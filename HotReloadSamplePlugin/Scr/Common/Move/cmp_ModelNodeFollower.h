#pragma once

#include <cstdint>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// このEntityのTransformを、親Entityのcmp_ModelRendererが持つModel nodeへ追従させる。
	// Effect / Weapon / Lightなど追従先の種類には依存しないTransform用コンポーネント。
	struct cmp_ModelNodeFollower final : public IComponent
	{
		bool enabled = true;
		std::string modelNodeName;

		// 既定は「座標だけ追従」。Effect Entity用途でModel nodeのRotation/Scaleを
		// 不要に引き継がないよう、Rotation/Scaleは明示的にONにする。
		bool followPosition = true;
		bool followRotation = false;
		bool followScale = false;

		// Model nodeローカル空間で加えるオフセット。
		DirectX::XMFLOAT3 positionOffset{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 rotationOffsetDegrees{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 scaleOffset{ 1.0f, 1.0f, 1.0f };

		// Runtime only. 任意ソケットが実モデルに無い場合、既存Boneへ
		// Animation側で作成したEmptyのローカル行列を追加して追従できる。
		bool useAdditionalLocalMatrix = false;
		DirectX::XMFLOAT4X4 additionalLocalMatrix{
			1.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 1.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 1.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f };

		// Runtime only. 保存しない。
		bool requestSnap = false;
		std::uintptr_t runtimeModelToken = 0;
		int runtimeNodeIndex = -1;
		std::string runtimeCachedNodeName;
		std::string runtimeStatus = "Waiting for parent model node";

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;
		void ExposeToEditorWithContext(World& world, Entity entity);

		void InvalidateRuntimeCache()
		{
			runtimeModelToken = 0;
			runtimeNodeIndex = -1;
			runtimeCachedNodeName.clear();
		}
	};
}


// HotReload registration macros in this project use the stable, unqualified
// component key ("cmp_ModelNodeFollower"). Keep the actual component in ECS,
// but expose the same global type spelling used by existing plugin components.
using cmp_ModelNodeFollower = ECS::cmp_ModelNodeFollower;

void Register_cmp_ModelNodeFollower(HotReload::HostContext& host, HotReload::SceneContext& scene);
