
#pragma once
#include <DirectXMath.h>

class Texture;
class GameObject;

class Material
{
public:
	enum class ShadingModel
	{
		Inherit,
		Lit,
		Unlit,
		Cartoon,
		// 発光（Emit）パスで描く。陰影を受けず、明るさ抽出にも乗る。
		Bright,
	};

	Material() = default;
	~Material() = default;

	void SetBaseColorFactor(const DirectX::XMFLOAT4& factor) { m_baseColorFactor = factor; }
	const DirectX::XMFLOAT4& GetBaseColorFactor() const { return m_baseColorFactor; }

	void SetBaseColorTexture(Texture* tex) { m_baseColorTexture = tex; }
	Texture* GetBaseColorTexture() const { return m_baseColorTexture; }

	void SetNormalTexture(Texture* tex) { m_normalTexture = tex; }
	Texture* GetNormalTexture() const { return m_normalTexture; }

	void SetHeightTexture(Texture* tex) { m_heightTexture = tex; }
	Texture* GetHeightTexture() const { return m_heightTexture; }

	void SetMetallicRoughnessTexture(Texture* tex) { m_metallicRoughnessTexture = tex; }
	Texture* GetMetallicRoughnessTexture() const { return m_metallicRoughnessTexture; }

	void SetOcclusionTexture(Texture* tex) { m_occlusionTexture = tex; }
	Texture* GetOcclusionTexture() const { return m_occlusionTexture; }

	void SetEmissiveTexture(Texture* tex) { m_emissiveTexture = tex; }
	Texture* GetEmissiveTexture() const { return m_emissiveTexture; }

	void EnableParallaxOcclusion(bool enabled) { m_enableParallaxOcclusion = enabled; }
	bool IsParallaxOcclusionEnabled() const { return m_enableParallaxOcclusion; }

	void SetParallaxHeightScale(float scale) { m_parallaxHeightScale = scale; }
	float GetParallaxHeightScale() const { return m_parallaxHeightScale; }

	void SetParallaxLayerRange(float minLayers, float maxLayers)
	{
		m_parallaxMinLayers = minLayers;
		m_parallaxMaxLayers = maxLayers;
	}
	float GetParallaxMinLayers() const { return m_parallaxMinLayers; }
	float GetParallaxMaxLayers() const { return m_parallaxMaxLayers; }

	void SetParallaxMaxTexCoordOffset(float maxOffset) { m_parallaxMaxTexCoordOffset = maxOffset; }
	float GetParallaxMaxTexCoordOffset() const { return m_parallaxMaxTexCoordOffset; }

	void SetNormalMapStrength(float strength) { m_normalMapStrength = strength; }
	float GetNormalMapStrength() const { return m_normalMapStrength; }

	void SetDetailUvScale(const DirectX::XMFLOAT2& scale) { m_detailUvScale = scale; }
	const DirectX::XMFLOAT2& GetDetailUvScale() const { return m_detailUvScale; }

	void SetDetailUvOffset(const DirectX::XMFLOAT2& offset) { m_detailUvOffset = offset; }
	const DirectX::XMFLOAT2& GetDetailUvOffset() const { return m_detailUvOffset; }

	void SetDetailUvScrollSpeed(const DirectX::XMFLOAT2& speed) { m_detailUvScrollSpeed = speed; }
	const DirectX::XMFLOAT2& GetDetailUvScrollSpeed() const { return m_detailUvScrollSpeed; }

	void SetDetailUvMapMode(unsigned int mode) { m_detailUvMapMode = mode; }
	unsigned int GetDetailUvMapMode() const { return m_detailUvMapMode; }

	void SetDetailUvClampToEdge(bool enabled) { m_detailUvClampToEdge = enabled; }
	bool GetDetailUvClampToEdge() const { return m_detailUvClampToEdge; }

	void SetDetailUvUseWorldSpace(bool enabled) { m_detailUvMapMode = enabled ? 2u : 0u; }
	bool GetDetailUvUseWorldSpace() const { return m_detailUvMapMode == 2u; }

	void SetDetailUvTransform(const DirectX::XMFLOAT2& scale, const DirectX::XMFLOAT2& offset, const DirectX::XMFLOAT2& scrollSpeed)
	{
		m_detailUvScale = scale;
		m_detailUvOffset = offset;
		m_detailUvScrollSpeed = scrollSpeed;
	}

	void SetTextureUvRegion(const DirectX::XMFLOAT2& minUv, const DirectX::XMFLOAT2& maxUv)
	{
		m_textureUvMin = minUv;
		m_textureUvMax = maxUv;
	}
	const DirectX::XMFLOAT2& GetTextureUvRegionMin() const { return m_textureUvMin; }
	const DirectX::XMFLOAT2& GetTextureUvRegionMax() const { return m_textureUvMax; }
	void SetTextureUvRotationRadians(float radians) { m_textureUvRotationRadians = radians; }
	float GetTextureUvRotationRadians() const { return m_textureUvRotationRadians; }
	void SetTextureUvFlip(bool flipX, bool flipY) { m_textureUvFlipX = flipX; m_textureUvFlipY = flipY; }
	bool GetTextureUvFlipX() const { return m_textureUvFlipX; }
	bool GetTextureUvFlipY() const { return m_textureUvFlipY; }
	void SetBaseTextureBrightness(float brightness) { m_baseTextureBrightness = brightness; }
	float GetBaseTextureBrightness() const { return m_baseTextureBrightness; }
	void SetTextureUvRepeat(bool enabled, unsigned int repeatX, unsigned int repeatY)
	{
		m_textureUvRepeatEnabled = enabled;
		m_textureUvRepeatX = (repeatX < 1u) ? 1u : ((repeatX > 128u) ? 128u : repeatX);
		m_textureUvRepeatY = (repeatY < 1u) ? 1u : ((repeatY > 128u) ? 128u : repeatY);
	}
	bool GetTextureUvRepeatEnabled() const { return m_textureUvRepeatEnabled; }
	unsigned int GetTextureUvRepeatX() const { return m_textureUvRepeatX; }
	unsigned int GetTextureUvRepeatY() const { return m_textureUvRepeatY; }
	DirectX::XMFLOAT2 GetTextureUvRegionScale() const
	{
		return DirectX::XMFLOAT2(m_textureUvMax.x - m_textureUvMin.x, m_textureUvMax.y - m_textureUvMin.y);
	}
	const DirectX::XMFLOAT2& GetTextureUvRegionOffset() const { return m_textureUvMin; }
	void ResetTextureUvRegion()
	{
		m_textureUvMin = { 0.0f, 0.0f };
		m_textureUvMax = { 1.0f, 1.0f };
		m_textureUvRotationRadians = 0.0f;
		m_textureUvFlipX = false;
		m_textureUvFlipY = false;
		m_textureUvRepeatEnabled = false;
		m_textureUvRepeatX = 1u;
		m_textureUvRepeatY = 1u;
		m_baseTextureBrightness = 1.0f;
	}

	bool HasBaseColorTexture() const { return m_baseColorTexture != nullptr; }

	void SetMetallic(float m) { m_metallic = m; }
	float GetMetallic() const { return m_metallic; }

	void SetRoughness(float r) { m_roughness = r; }
	float GetRoughness() const { return m_roughness; }

	void SetEmissive(const DirectX::XMFLOAT3& e) { m_emissive = e; }
	const DirectX::XMFLOAT3& GetEmissive() const { return m_emissive; }

	void SetIOR(float value) { m_ior = value; }
	float GetIOR() const { return m_ior; }

	void SetSpecularStrength(float value) { m_specularStrength = value; }
	float GetSpecularStrength() const { return m_specularStrength; }

	void SetAOStrength(float value) { m_aoStrength = value; }
	float GetAOStrength() const { return m_aoStrength; }

	void SetClearcoat(float value) { m_clearcoat = value; }
	float GetClearcoat() const { return m_clearcoat; }

	void SetTransmission(float value) { m_transmission = value; }
	float GetTransmission() const { return m_transmission; }

	void SetShadingModel(ShadingModel model) { m_shadingModel = model; }
	ShadingModel GetShadingModel() const { return m_shadingModel; }

	// 半透明として描くかどうか。
	// ONにするとアルファブレンドのTrailパスへ回り、
	// ベースカラーのアルファ（テクスチャのアルファ×baseColorFactor.w）がそのまま効く。
	// OFFのままだとアルファはカットアウト（0.5でクリップ）として扱われる。
	void SetTransparent(bool enable) { m_transparent = enable; }
	bool IsTransparent() const { return m_transparent; }

	// 軸フェード。指定軸に沿ってアルファを落とす。
	// mode: 0=無効 / 1=LocalX / 2=LocalY / 3=LocalZ / 4=WorldY / 5=CameraDistance
	void SetAxisFade(int mode, float start, float end, float curve, float minAlpha)
	{
		m_axisFadeMode = mode;
		m_axisFadeStart = start;
		m_axisFadeEnd = end;
		m_axisFadeCurve = curve;
		m_axisFadeMinAlpha = minAlpha;
	}
	int   GetAxisFadeMode() const { return m_axisFadeMode; }
	float GetAxisFadeStart() const { return m_axisFadeStart; }
	float GetAxisFadeEnd() const { return m_axisFadeEnd; }
	float GetAxisFadeCurve() const { return m_axisFadeCurve; }
	float GetAxisFadeMinAlpha() const { return m_axisFadeMinAlpha; }

private:
	DirectX::XMFLOAT4 m_baseColorFactor{ 1.0f, 1.0f, 1.0f, 1.0f };
	Texture* m_baseColorTexture = nullptr;
	Texture* m_normalTexture = nullptr;
	Texture* m_heightTexture = nullptr;
	Texture* m_metallicRoughnessTexture = nullptr;
	Texture* m_occlusionTexture = nullptr;
	Texture* m_emissiveTexture = nullptr;
	bool     m_enableParallaxOcclusion = false;
	float    m_parallaxHeightScale = 0.015f;
	float    m_parallaxMinLayers = 8.0f;
	float    m_parallaxMaxLayers = 24.0f;
	float    m_parallaxMaxTexCoordOffset = 0.01f;
	float    m_normalMapStrength = 1.0f;
	DirectX::XMFLOAT2 m_detailUvScale{ 1.0f, 1.0f };
	DirectX::XMFLOAT2 m_detailUvOffset{ 0.0f, 0.0f };
	DirectX::XMFLOAT2 m_detailUvScrollSpeed{ 0.0f, 0.0f };
	unsigned int      m_detailUvMapMode = 0;
	bool              m_detailUvClampToEdge = false;

	// 画像アトラス / 切り出し用のUV範囲。既定は画像全体。
	DirectX::XMFLOAT2 m_textureUvMin{ 0.0f, 0.0f };
	DirectX::XMFLOAT2 m_textureUvMax{ 1.0f, 1.0f };
	// ベース画像の貼り付け向き。UVセル中心(0.5,0.5)を基準に回転/反転する。
	float             m_textureUvRotationRadians = 0.0f;
	bool              m_textureUvFlipX = false;
	bool              m_textureUvFlipY = false;
	// 小さい画像を大きいモデルへ貼る場合のタイル繰り返し。連続UVをWrap samplerへ渡して継ぎ目なく反復する。
	bool              m_textureUvRepeatEnabled = false;
	unsigned int      m_textureUvRepeatX = 1u;
	unsigned int      m_textureUvRepeatY = 1u;
	// ベース画像だけの明るさ倍率。影響を受けすぎる画像の補正用。
	float             m_baseTextureBrightness = 1.0f;

	float             m_metallic = 0.0f;
	float             m_roughness = 1.0f;
	DirectX::XMFLOAT3 m_emissive = { 0.0f, 0.0f, 0.0f };
	float             m_ior = 1.5f;
	float             m_specularStrength = 1.0f;
	float             m_aoStrength = 1.0f;
	float             m_clearcoat = 0.0f;
	float             m_transmission = 0.0f;
	ShadingModel      m_shadingModel = ShadingModel::Inherit;
	bool              m_transparent = false;
	int               m_axisFadeMode = 0;
	float             m_axisFadeStart = 0.0f;
	float             m_axisFadeEnd = 0.0f;
	float             m_axisFadeCurve = 1.0f;
	float             m_axisFadeMinAlpha = 0.0f;
};
