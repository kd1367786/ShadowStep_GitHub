#ifndef STANDARD_SHADER_LIT_VARYINGS_HLSLI
#define STANDARD_SHADER_LIT_VARYINGS_HLSLI

// Lit の頂点段 (Lit_VS / Lit_MS) -> 画素段 (Lit_PS) の受け渡し。
// 注意: inc_ShaderHeader.hlsli にはインクルードガードが無いので、ここでは読み込まない。
//       使う側で先に inc_ShaderHeader.hlsli（または MeshletCommon.hlsli）を読み込んでおくこと。
//
// 以前は metallic / 各種テクスチャ有無 / POM / 詳細UV / PBR拡張 / ディゾルブ色などの「オブジェクト単位の定数」まで
// 頂点ごとに補間して渡しており、1 頂点あたり約 80 float あった。
// Mesh Shader では 64 頂点分の出力がまとめてグループ内に置かれるため、出力が大きいと同時に動かせるグループ数が減る。
// 定数は画素段で g_ObjectData から直接読み、ここでは本当に頂点ごとに変わる値とオブジェクト番号だけを渡す（約 32 float）。
struct LitVaryings
{
	float4 pos : SV_POSITION;
	float3 worldPos : POSITION;
	float3 localPos : TEXCOORD14;
	float3 normal : NORMAL;
	float4 tangent : TANGENT;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float4 axisFadeParam : TEXCOORD23;
	float4 dissolveCoord : TEXCOORD24;
	// g_ObjectData の絶対インデックス（g_ObjectBaseIndex + instance）。
	nointerpolation uint objectIndex : OBJECTINDEX;
};

// 頂点段で計算する、頂点ごとに変わる値。Lit_VS と Lit_MS で同じ式を使うためにまとめる。
void WriteLitVaryings(
	ObjectData obj,
	uint objectIndex,
	float4 localPos,
	float4 worldPos,
	float3 worldNormal,
	float3 worldTangent,
	float tangentSign,
	float4 vertexColor,
	float2 vertexUv,
	out LitVaryings o)
{
	o.pos = mul(mul(worldPos, mView), mProj);
	o.worldPos = worldPos.xyz;
	o.localPos = localPos.xyz;
	o.normal = normalize(worldNormal);
	o.tangent = float4(normalize(worldTangent), tangentSign);
	o.col = obj.color * vertexColor;
	o.uv = ApplyTextureUvTransform(vertexUv, obj.textureUvTransform, obj.textureUvFlags);
	o.axisFadeParam = BuildAxisFadeParam(obj.axisFade, obj.axisFadeExtra, localPos.xyz, worldPos.xyz, CamPos);
	float4 unusedDissolveParam;
	float4 unusedDissolveColor;
	BuildDissolveVaryings(obj, localPos.xyz, o.dissolveCoord, unusedDissolveParam, unusedDissolveColor);
	o.objectIndex = objectIndex;
}

// 画素段で使う入力。フィールド名は以前の PSInput と同じにしてあるので、Lit_PS の本体はそのまま読める。
struct LitSurfaceInput
{
	float4 pos;
	float3 worldPos;
	float3 localPos;
	float3 normal;
	float4 tangent;
	float4 col;
	float2 uv;
	float useTex;

	float3 emissive;
	float metallic;
	float roughness;

	float shadowReceiveStrength;
	float shadowSoftness;
	float useNormalMap;
	float useHeightMap;
	float4 pomParam0;
	float normalMapStrength;
	float4 detailUvTransform;
	float4 detailUvAnimation;
	float detailUvMode;
	float detailUvClampToEdge;
	float useMetallicRoughnessMap;
	float useOcclusionMap;
	float useEmissiveMap;
	float4 pbrExtra0;
	float4 pbrExtra1;
	float4 waterSparkle;
	float waterReflectionRoughness;
	float4 axisFadeParam;
	float4 dissolveCoord;
	float4 dissolveParam;
	float4 dissolveColor;
};

// 受け取った頂点段の値と g_ObjectData から、以前と同じ内容の入力を組み立てる。
// 定数の詰め方は以前 Lit_VS / Lit_MS で行っていたものと同一。
LitSurfaceInput ExpandLitVaryings(LitVaryings v)
{
	const ObjectData obj = g_ObjectData[v.objectIndex];

	LitSurfaceInput s;
	s.pos = v.pos;
	s.worldPos = v.worldPos;
	s.localPos = v.localPos;
	s.normal = v.normal;
	s.tangent = v.tangent;
	s.col = v.col;
	s.uv = v.uv;
	s.axisFadeParam = v.axisFadeParam;
	s.dissolveCoord = v.dissolveCoord;

	s.useTex = (float)obj.useTexture;
	s.emissive = obj.emissive;
	s.metallic = obj.metallic;
	s.roughness = obj.roughness;
	s.shadowReceiveStrength = obj.shadowReceiveStrength;
	s.shadowSoftness = obj.shadowSoftness;
	s.useNormalMap = (float)obj.useNormalMap;
	s.useHeightMap = (float)obj.useHeightMap;
	s.pomParam0 = float4(obj.pomHeightScale, obj.pomMinLayers, obj.pomMaxLayers, obj.pomMaxTexCoordOffset);
	s.normalMapStrength = obj.normalMapStrength;
	s.detailUvTransform = obj.detailUvTransform;
	s.detailUvAnimation = obj.detailUvAnimation;
	s.detailUvMode = (float)obj.detailUvMode;
	s.detailUvClampToEdge = (float)obj.detailUvClampToEdge;
	s.useMetallicRoughnessMap = (float)obj.useMetallicRoughnessMap;
	s.useOcclusionMap = (float)obj.useOcclusionMap;
	s.useEmissiveMap = (float)obj.useEmissiveMap;
	s.pbrExtra0 = obj.pbrExtra0;
	s.pbrExtra1 = obj.pbrExtra1;
	s.waterSparkle = float4(obj.meshDeform5.x, obj.meshDeform5.y, obj.meshDeform5.z, obj.meshDeform1.y);
	s.waterReflectionRoughness = obj.meshDeform5.w;

	// ディゾルブの param / color はオブジェクト定数だけで決まる（位置は coord 側にしか効かない）。
	float4 unusedCoord;
	BuildDissolveVaryings(obj, v.localPos, unusedCoord, s.dissolveParam, s.dissolveColor);
	return s;
}

#endif // STANDARD_SHADER_LIT_VARYINGS_HLSLI
