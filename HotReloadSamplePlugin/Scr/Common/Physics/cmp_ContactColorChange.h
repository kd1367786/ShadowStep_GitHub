#pragma once

#include <cstdint>
#include <imgui.h>
#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/Physics/PhysicsTypes.h"

namespace ECS
{
	// 接触中だけ描画色を変えるシンプルな反応コンポーネント。
	// 必要なもの:
	// 任意の反映先:
	struct cmp_ContactColorChange : public IComponent
	{
		bool enabled = true;
		bool applyToModelRenderer = true;
		bool applyToSpriteRenderer = true;
		bool restoreNormalColorWhenNotTouching = true;

		// Physics::CollisionType マスクで接触対象を絞り込む。
		uint32_t targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

		DirectX::XMFLOAT4 normalColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 touchColor{ 1.0f, 0.25f, 0.25f, 1.0f };

		// 実行時状態（保存しない）。
		bool isTouchingNow = false;
		int overlapCount = 0;

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
	};
}
// 後方互換用の型エイリアス。新しいコードでは cmp_ContactColorChange を使う。
namespace ECS { using ContactColorChangeComponent = cmp_ContactColorChange; }
