#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <json.hpp>

namespace ECS
{
	struct cmp_TerrainRenderer;

	// 地形データの保存形式 (Scene JSON / プリセット JSON / 高さ・レイヤー PNG) の読み書き。
	// 大きな高さ・重み配列は Base64 で JSON に埋め込み、読み込み時のデコード結果はメモリとディスクにキャッシュする。
	class TerrainSerializer
	{
	public:
		using Json = nlohmann::json;

		// Scene / ECSObject JSON への保存・読込 (cmp_TerrainRenderer::SaveData / LoadData から呼ぶ)。
		static void Save(const cmp_TerrainRenderer& terrain, Json& json);
		static void Load(cmp_TerrainRenderer& terrain, const Json& json);

		// 16bit グレースケールの高さ PNG。画像サイズは Resolution X x Z と一致している必要がある。
		static bool SaveHeightPng(const cmp_TerrainRenderer& terrain, const std::string& path);
		static bool LoadHeightPng(cmp_TerrainRenderer& terrain, const std::string& path);
		// セルごとの代表レイヤー番号の PNG (互換用。滑らかな重みは JSON 側に持つ)。
		static bool SaveLayerPng(const cmp_TerrainRenderer& terrain, const std::string& path);
		static bool LoadLayerPng(cmp_TerrainRenderer& terrain, const std::string& path);
		// 地形一式のプリセット JSON (Data/Render 配下)。
		static bool SaveTerrainPreset(const cmp_TerrainRenderer& terrain, const std::string& path);
		static bool LoadTerrainPreset(cmp_TerrainRenderer& terrain, const std::string& path);

		static std::string EncodeBase64(const std::uint8_t* data, size_t size);
	};
}
