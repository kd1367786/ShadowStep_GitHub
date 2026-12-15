#pragma once

#include "Scr/Common/Render/cmp_ModelRenderer.h"

#include <string>

// Shared POM エディタ。選択中の複数の ModelRenderer へ、ワールド空間で連続する1組の
// Base / Normal / Height テクスチャと POM 設定を一括で当てる (Inspector の Material タブから使う)。
namespace SharedPomEditor
{
	// primary: Inspector で開いている ModelRenderer。テクスチャ選択ダイアログの開始位置に使う。
	// source / sourcePart: 「Load From Source Part」で読み込む元の設定。
	// 対象へ適用したフレームは true (ModelData を複製することがあるため、呼び出し側は古い参照を使わずに終える)。
	bool DrawPanel(
		const ECS::cmp_ModelRenderer& primary,
		ECS::World* world,
		ECS::Entity primaryEntity,
		const ECS::cmp_ModelRenderer::PartMaterialOverride& source,
		int sourcePart,
		bool sourceIsAllParts,
		const std::string& sourcePreview);
}
