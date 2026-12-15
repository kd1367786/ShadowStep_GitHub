#pragma once

#include <string>

namespace ECS
{
	struct cmp_TerrainRenderer;

	// cmp_TerrainRenderer の Inspector 表示。項目ごとに関数を分け、地形の処理そのものはコンポーネント側を呼ぶ。
	class TerrainInspector
	{
	public:
		static void Draw(cmp_TerrainRenderer& terrain);

	private:
		static void DrawAreaSection(cmp_TerrainRenderer& terrain);
		static void DrawTransformScaleConversion(cmp_TerrainRenderer& terrain);
		static void DrawMeshDetailSection(cmp_TerrainRenderer& terrain);
		static void DrawRenderingPerformanceSection(cmp_TerrainRenderer& terrain);
		static void DrawColliderSection(cmp_TerrainRenderer& terrain);
		static void DrawBrushSection(cmp_TerrainRenderer& terrain);
		static void DrawTextureBlendingSection(cmp_TerrainRenderer& terrain);
		static void DrawDirectTileSettings(cmp_TerrainRenderer& terrain);
		static bool DrawBlendTextureSettings(cmp_TerrainRenderer& terrain);
		static void DrawEditorUpdateBudgets(cmp_TerrainRenderer& terrain);
		static void DrawPomSection(cmp_TerrainRenderer& terrain);
		static void DrawHeightEditingSection(cmp_TerrainRenderer& terrain);
		static void DrawTextureLayerSection(cmp_TerrainRenderer& terrain);
		static void DrawFileSection(cmp_TerrainRenderer& terrain);
		static void DrawStatus(cmp_TerrainRenderer& terrain);

		// テクスチャパスの入力欄と Browse / Clear ボタン。編集されたら true、すぐ読み直すべき時は reloadNow を立てる。
		static bool DrawTexturePathField(const char* label, const char* id, std::string& path, bool& reloadNow);
	};
}
