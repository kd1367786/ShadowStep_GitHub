#include "Pch.h"
#include "Scr/Common/Render/sys_RenderString2D.h"

// 実装側だけが必要とする依存。PCHやFramework.hに直接あるヘッダーは重複させない。
#include "Framework/Core/Logger.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Common/Ui/cmp_CurvedUi2D.h"
#include "Scr/Common/Ui/sys_ScrollView2D.h"

#include <imgui_internal.h>

namespace ECS
{

Math::Matrix sys_RenderString2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
{
	(void)e;
	if (depth > 64)
	{
		return tr.world;
	}

	Math::Matrix parentWorld = Math::Matrix::Identity;
	if (tr.hasParent && tr.parent.IsValid() && world.IsAlive(tr.parent))
	{
		if (const auto* parent = world.Get<TransformComponent>(tr.parent))
		{
			parentWorld = BuildFreshTransformWorldMatrix(world, tr.parent, *parent, depth + 1);
		}
	}

	return tr.transform.GetLocalMatrixSM() * parentWorld;
}

uint32_t sys_RenderString2D::DecodeUtf8Codepoint(const std::string& bytes)
{
	if (bytes.empty()) return 0;
	const unsigned char c0 = static_cast<unsigned char>(bytes[0]);
	if ((c0 & 0x80u) == 0u) return c0;

	if ((c0 & 0xE0u) == 0xC0u && bytes.size() >= 2)
	{
		const unsigned char c1 = static_cast<unsigned char>(bytes[1]);
		return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
	}
	if ((c0 & 0xF0u) == 0xE0u && bytes.size() >= 3)
	{
		const unsigned char c1 = static_cast<unsigned char>(bytes[1]);
		const unsigned char c2 = static_cast<unsigned char>(bytes[2]);
		return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
	}
	if ((c0 & 0xF8u) == 0xF0u && bytes.size() >= 4)
	{
		const unsigned char c1 = static_cast<unsigned char>(bytes[1]);
		const unsigned char c2 = static_cast<unsigned char>(bytes[2]);
		const unsigned char c3 = static_cast<unsigned char>(bytes[3]);
		return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
	}
	return c0;
}

float sys_RenderString2D::GetDefaultAtlasFontSize()
{
	// ImGui 1.92系では ImFont::FontSize が存在しない環境があるため、
	// ImFont の内部メンバーへ直接触れない。Editor側の現在サイズだけを安全に使う。
	if (ImGui::GetCurrentContext())
	{
		const float currentSize = ImGui::GetFontSize();
		if (std::isfinite(currentSize) && currentSize > 1.0f) return currentSize;
	}
	return 18.0f;
}

ImFont* sys_RenderString2D::GetDefaultFontSafe()
{
	if (!ImGui::GetCurrentContext()) return nullptr;
	ImGuiIO& io = ImGui::GetIO();
	if (io.FontDefault) return io.FontDefault;
	if (io.Fonts && io.Fonts->Fonts.Size > 0) return io.Fonts->Fonts[0];
	return nullptr;
}

float sys_RenderString2D::GetStableAtlasFontSize(const cmp_StringRender& text, const std::string& fontPath, float displayFontSize)
{
	(void)fontPath;
	// StringRenderは描画中に任意サイズBakeを増やさず、Update/EditorPreview側で
	// あらかじめ決めた安全なBakeサイズだけをGPUへアップロードする。
	// 大きい文字だけ表示サイズに近いAtlasを使い、128px固定拡大による粗さを抑える。
	float requested = RuntimeFontManager::GetRuntimeBakeSize();
	if (text.highQualityLargeText)
	{
		const float scale = std::clamp(text.fontBakeScale, 1.0f, 3.0f);
		const float maxBake = std::clamp(text.maxFontBakeSize, 128.0f, 512.0f);
		// 文字の大きさは 2D キャンバス単位。実際に画面へ出るピクセル数で Bake を選ぶ。
		requested = std::clamp(displayFontSize * Sprite2DCanvas::Scale() * scale, 1.0f, maxBake);
	}
	return RuntimeFontManager::GetRuntimeBakeSize(requested);
}

void sys_RenderString2D::NoteGlyphAtlasDependency(ImFont* font, float atlasFontSize, uint32_t codepoint)
{
	if (!font || codepoint == 0) return;

	const int roundedSize = std::clamp(static_cast<int>(std::lround(std::max(1.0f, atlasFontSize) * 64.0f)), 1, 256 * 64);
	size_t key = reinterpret_cast<size_t>(font);
	key ^= static_cast<size_t>(roundedSize) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);
	key ^= static_cast<size_t>(codepoint) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);

	if (s_seenGlyphBakeKeys.insert(key).second && s_fontAtlasTexture.GetResource())
	{
		// ImGui 1.92以降はサイズ/文字ごとにBaked glyphが後から増えることがある。
		// 新しい文字を使った直後に古いFontAtlasテクスチャを使い回すと、UVだけ新しく
		// ピクセルが古い状態になり、文字が欠けたり他の文字に化ける。
		s_forceFontAtlasRebuild = true;
	}
}

sys_RenderString2D::FontGlyphLookup sys_RenderString2D::LookupFontGlyph(ImFont* font, float atlasFontSize, float drawScale, uint32_t codepoint)
{
	FontGlyphLookup out{};
	if (!font || codepoint == 0) return out;

	const float safeAtlasSize = std::max(1.0f, atlasFontSize);
	NoteGlyphAtlasDependency(font, safeAtlasSize, codepoint);

#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
	// Dear ImGui 1.92+ は AddText/CalcTextSizeA に渡したサイズごとに
	// 動的にBaked glyphを増やし、DX12バックエンドがFontAtlas Textureを更新する。
	// StringRenderのサイズ変更中にこれが走るとCopyTextureRegionで落ちるため、
	// 既に決めた安全な atlasFontSize だけを参照し、見た目のサイズは矩形側で拡縮する。
	float actualBakedSize = safeAtlasSize;
	auto* baked = font->GetFontBaked(safeAtlasSize);
	if (!baked)
	{
		const float fallbackBakeSize = RuntimeFontManager::GetRuntimeBakeSize();
		if (std::abs(fallbackBakeSize - safeAtlasSize) > 0.5f)
		{
			baked = font->GetFontBaked(fallbackBakeSize);
			actualBakedSize = fallbackBakeSize;
		}
	}
	if (baked)
	{
		// LockBakedSizesのFontでは要求サイズに最も近い既存Bakeが返るため、実際のBakeサイズで拡縮する。
		if (baked->Size > 0.0f) actualBakedSize = baked->Size;
		out.glyph = baked->FindGlyph(static_cast<ImWchar>(codepoint));
		if (!out.glyph && codepoint != static_cast<uint32_t>('?'))
		{
			out.glyph = baked->FindGlyph(static_cast<ImWchar>('?'));
		}
		const float desiredDrawSize = safeAtlasSize * std::max(0.0001f, drawScale);
		out.scale = desiredDrawSize / std::max(1.0f, actualBakedSize);
	}
#else
	out.glyph = font->FindGlyph(static_cast<ImWchar>(codepoint));
	if (!out.glyph && codepoint != static_cast<uint32_t>('?'))
	{
		out.glyph = font->FindGlyph(static_cast<ImWchar>('?'));
	}
	const float legacyBaseSize = GetDefaultAtlasFontSize();
	out.scale = std::max(1.0f, atlasFontSize) / std::max(1.0f, legacyBaseSize);
	out.scale *= std::max(0.0001f, drawScale);
#endif
	return out;
}

void sys_RenderString2D::PrimeGlyphForAtlas(ImFont* font, float atlasFontSize, uint32_t codepoint)
{
	(void)LookupFontGlyph(font, atlasFontSize, 1.0f, codepoint);
}

DirectX::XMFLOAT2 sys_RenderString2D::ResolveGamePosition(World& world, Entity e, cmp_StringRender& text)
{
	if (text.useFixedScreenPosition)
	{
		return { text.fixedScreenPosition.x + text.offset.x, text.fixedScreenPosition.y + text.offset.y };
	}

	DirectX::XMFLOAT2 p{ text.offset.x, text.offset.y };
	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;

		if (text.centerToTransformPosition)
		{
			p = { tr->world._41 + text.offset.x, tr->world._42 + text.offset.y };
		}
		else
		{
			const DirectX::XMMATRIX w = static_cast<DirectX::XMMATRIX>(tr->world);
			const DirectX::XMVECTOR local = DirectX::XMVectorSet(text.offset.x, text.offset.y, 0.0f, 1.0f);
			const DirectX::XMVECTOR wp = DirectX::XMVector3TransformCoord(local, w);
			DirectX::XMFLOAT3 out{};
			DirectX::XMStoreFloat3(&out, wp);
			p = { out.x, out.y };
		}
	}
	return p;
}

DirectX::XMFLOAT2 sys_RenderString2D::ResolvePivot(const cmp_StringRender& text)
{
	if (!text.useFixedScreenPosition && text.centerToTransformPosition)
	{
		return { 0.5f, 0.5f };
	}
	return {
		std::clamp(text.pivot.x, 0.0f, 1.0f),
		std::clamp(text.pivot.y, 0.0f, 1.0f)
	};
}

DirectX::XMFLOAT4 sys_RenderString2D::ApplyOpacity(DirectX::XMFLOAT4 color, float alpha)
{
	color.w *= std::clamp(alpha, 0.0f, 1.0f);
	return color;
}

DirectX::XMFLOAT4 sys_RenderString2D::LerpColor(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
{
	t = std::clamp(t, 0.0f, 1.0f);
	return DirectX::XMFLOAT4(
		a.x + (b.x - a.x) * t,
		a.y + (b.y - a.y) * t,
		a.z + (b.z - a.z) * t,
		a.w + (b.w - a.w) * t);
}

ImFont* sys_RenderString2D::ResolveFontForPath(cmp_StringRender& text, const std::string& fontPath, float fontSize)
{
	if (!ImGui::GetCurrentContext()) return nullptr;
	if (fontPath.empty())
	{
		return GetDefaultFontSafe();
	}

	if (!cmp_StringRender::IsSupportedFontPath(fontPath))
	{
		text.m_editorLastFontLoadFailed = true;
		return GetDefaultFontSafe();
	}

	bool failed = false;
	ImFont* font = RuntimeFontManager::Instance().RequestFont(fontPath, fontSize, &failed);
	if (failed)
	{
		text.m_editorLastFontLoadFailed = true;
	}
	return font ? font : GetDefaultFontSafe();
}

ImFont* sys_RenderString2D::ResolveFont(cmp_StringRender& text, float fontSize)
{
	text.m_editorLastFontLoadFailed = false;
	return ResolveFontForPath(text, text.fontPath, fontSize);
}

DirectX::XMFLOAT4 sys_RenderString2D::ResolveGlyphColorAt(const GlyphDraw& glyph, const ImVec2& totalSize, float sampleX, float sampleY, float timeSeconds)
{
	return cmp_StringRender::EvaluateGradientColorAt(glyph.style, sampleX, sampleY, totalSize.x, totalSize.y, timeSeconds);
}

bool sys_RenderString2D::EnsureWhiteTexture()
{
	if (s_whiteTexture.GetResource()) return true;
	const uint8_t rgba[4] = { 255, 255, 255, 255 };
	return s_whiteTexture.CreateFromRGBA8(rgba, 1, 1, Texture::ColorSpace::Linear);
}

uint64_t sys_RenderString2D::MixAtlasStamp(uint64_t h, uint64_t v)
{
	h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
	return h;
}

uint64_t sys_RenderString2D::ComputeAtlasLayoutStamp(const ImFontAtlas* atlas)
{
	uint64_t h = 1469598103934665603ull;
	const ImTextureData* tex = atlas ? atlas->TexData : nullptr;
	h = MixAtlasStamp(h, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tex)));
	if (tex)
	{
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(tex->UniqueID)));
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(tex->Width)));
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(tex->Height)));
	}
	return h;
}

uint64_t sys_RenderString2D::ComputeAtlasContentStamp(const ImFontAtlas* atlas)
{
	uint64_t h = ComputeAtlasLayoutStamp(atlas);
	if (atlas && atlas->Builder)
	{
		const ImFontAtlasBuilder* b = atlas->Builder;
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(b->RectsPackedCount)));
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(b->RectsPackedSurface)));
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(b->RectsDiscardedCount)));
		h = MixAtlasStamp(h, static_cast<uint64_t>(static_cast<uint32_t>(b->RectsDiscardedSurface)));
	}
	return h;
}

void sys_RenderString2D::MarkFontAtlasUploaded(const ImFontAtlas* atlas)
{
	s_fontAtlasUploadedLayoutStamp = ComputeAtlasLayoutStamp(atlas);
	s_fontAtlasUploadedContentStamp = ComputeAtlasContentStamp(atlas);
}

bool sys_RenderString2D::EnsureFontAtlasTexture(bool allowGpuUpload)
{
	if (!ImGui::GetCurrentContext()) return false;

	const int cachedFontCount = RuntimeFontManager::Instance().GetCachedFontCount();

	// 描画中はGetTexDataAsRGBA32()すら呼ばない。
	// ImGui 1.92+ではこの呼び出しがAtlas更新要求を確定させるため、
	// Scene切替直後の描画CommandListと競合すると95%表示のままGPUが止まる。
	if (!allowGpuUpload)
	{
		// 送った後にアトラスが並べ直されていたら、今のUVは古いテクスチャと合わない。
		// 化けた文字を出すより、このフレームだけ出さずに次のUpdateで送り直す。
		return s_fontAtlasTexture.GetResource() != nullptr &&
			!s_forceFontAtlasRebuild &&
			s_fontAtlasCachedFontCount == cachedFontCount &&
			s_fontAtlasUploadedLayoutStamp == ComputeAtlasLayoutStamp(ImGui::GetIO().Fonts);
	}

	ImFontAtlas* atlas = ImGui::GetIO().Fonts;
	if (!atlas) return false;

	unsigned char* pixels = nullptr;
	int width = 0;
	int height = 0;
	{
		Debug::CpuScope scope("StringRender/Atlas GetTexDataAsRGBA32");
		atlas->GetTexDataAsRGBA32(&pixels, &width, &height);
	}
	if (!pixels || width <= 0 || height <= 0) return false;
	const bool needRebuild =
		s_forceFontAtlasRebuild ||
		!s_fontAtlasTexture.GetResource() ||
		s_fontAtlasWidth != width ||
		s_fontAtlasHeight != height ||
		s_fontAtlasCachedFontCount != cachedFontCount ||
		s_fontAtlasUploadedContentStamp != ComputeAtlasContentStamp(atlas);

	if (!needRebuild)
	{
		return true;
	}

	// アトラスの大きさが同じなら作り直さない（文字や文字サイズが増えただけ）。
	// 前回送った中身と比べて変わった行だけを、同じテクスチャへ書き込む（GPU 待ちも作り直しもしない）。
	// 並べ直しで中身が大きく動いた時も、変わった行をすべて送るので結果は同じになる。
	const size_t atlasBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	static const bool s_disablePartialUpdate = []()
	{
		wchar_t buf[8]{};
		const DWORD len = ::GetEnvironmentVariableW(L"PROJECT1_NO_ATLAS_PATCH", buf, 8);
		return len > 0 && buf[0] != L'0';
	}();
	if (!s_disablePartialUpdate &&
		s_fontAtlasTexture.GetResource() &&
		s_fontAtlasWidth == width &&
		s_fontAtlasHeight == height &&
		s_fontAtlasUploadedPixels.size() == atlasBytes)
	{
		Debug::CpuScope patchScope("StringRender/Atlas partial update");
		const size_t pitch = static_cast<size_t>(width) * 4u;
		int firstRow = -1, lastRow = -1;
		for (int row = 0; row < height; ++row)
		{
			const size_t offset = static_cast<size_t>(row) * pitch;
			if (std::memcmp(pixels + offset, s_fontAtlasUploadedPixels.data() + offset, pitch) != 0)
			{
				if (firstRow < 0) firstRow = row;
				lastRow = row;
			}
		}
		if (firstRow < 0)
		{
			s_fontAtlasCachedFontCount = cachedFontCount;
			s_forceFontAtlasRebuild = false;
			MarkFontAtlasUploaded(atlas);
			return true;
		}
		if (s_fontAtlasTexture.UpdateRGBA8Rows(pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
			static_cast<uint32_t>(firstRow), static_cast<uint32_t>(lastRow + 1)))
		{
			const size_t begin = static_cast<size_t>(firstRow) * pitch;
			const size_t end = static_cast<size_t>(lastRow + 1) * pitch;
			std::memcpy(s_fontAtlasUploadedPixels.data() + begin, pixels + begin, end - begin);
			s_fontAtlasCachedFontCount = cachedFontCount;
			s_forceFontAtlasRebuild = false;
			MarkFontAtlasUploaded(atlas);
			return true;
		}
		// 書き込めなかった時は、下の作り直しへ進む。
	}

	Debug::Logger::Instance().Info("StringRender", "Font atlas full rebuild: %dx%d -> %dx%d, fonts %d -> %d, force=%d, hasTex=%d",
		s_fontAtlasWidth, s_fontAtlasHeight, width, height, s_fontAtlasCachedFontCount, cachedFontCount,
		s_forceFontAtlasRebuild ? 1 : 0, s_fontAtlasTexture.GetResource() ? 1 : 0);

	// GPUアップロードはUpdate/EditorPreview側だけで行う。
	// 作り直す前に GPU を待つ。Texture::Term() は古いテクスチャとディスクリプタをすぐ解放するので、
	// まだ GPU で描いている途中のフレームが古いアトラスを読むとデバイスが止まる（フレームレートが高い時に起きていた）。
	// 作り直しはフォントが増えた時など数回だけなので、待っても重くならない。
	if (s_fontAtlasTexture.GetResource())
	{
		Dx12Device::Instance().WaitForGpu();
	}

	// 何で作り直しになったかを計測の内訳に残す（アトラスが広がった / フォントが増えた / 強制）。
	const char* rebuildReason =
		(s_fontAtlasWidth != width || s_fontAtlasHeight != height) ? "StringRender/Atlas GPU upload (atlas grew)"
		: (s_fontAtlasCachedFontCount != cachedFontCount) ? "StringRender/Atlas GPU upload (font added)"
		: "StringRender/Atlas GPU upload (forced or first)";
	char rebuildSize[64];
	std::snprintf(rebuildSize, sizeof(rebuildSize), "%dx%d -> %dx%d", s_fontAtlasWidth, s_fontAtlasHeight, width, height);
	Debug::CpuScope uploadScope(rebuildReason, rebuildSize);
	if (!s_fontAtlasTexture.CreateFromRGBA8(
		pixels,
		static_cast<uint32_t>(width),
		static_cast<uint32_t>(height),
		Texture::ColorSpace::Linear))
	{
		return false;
	}

	s_fontAtlasWidth = width;
	s_fontAtlasHeight = height;
	s_fontAtlasCachedFontCount = cachedFontCount;
	s_forceFontAtlasRebuild = false;
	s_fontAtlasUploadedPixels.assign(pixels, pixels + atlasBytes);
	MarkFontAtlasUploaded(atlas);
	return true;
}

DirectX::XMMATRIX sys_RenderString2D::ApplySpriteTransformScaleMode(const DirectX::XMMATRIX& matrix, int transformScaleMode)
{
	const auto mode = static_cast<cmp_SpriteRenderer::TransformScaleMode>(std::clamp(transformScaleMode, 0, 4));
	if (mode == cmp_SpriteRenderer::TransformScaleMode::Free)
	{
		return matrix;
	}

	Math::Matrix m(matrix);
	Math::Vector3 scale{};
	Math::Quaternion rotation{};
	Math::Vector3 translation{};
	if (!m.Decompose(scale, rotation, translation))
	{
		return matrix;
	}

	const float absX = std::abs(scale.x);
	const float absY = std::abs(scale.y);
	const float maxAbs = std::max(absX, absY);
	float uniform = maxAbs;

	switch (mode)
	{
	case cmp_SpriteRenderer::TransformScaleMode::UniformMin:
		uniform = std::min(absX, absY);
		if (uniform <= 0.000001f) uniform = maxAbs;
		break;
	case cmp_SpriteRenderer::TransformScaleMode::FollowX:
		uniform = (absX > 0.000001f) ? absX : absY;
		break;
	case cmp_SpriteRenderer::TransformScaleMode::FollowY:
		uniform = (absY > 0.000001f) ? absY : absX;
		break;
	case cmp_SpriteRenderer::TransformScaleMode::UniformMax:
	default:
		uniform = maxAbs;
		break;
	}

	if (uniform <= 0.000001f || !std::isfinite(uniform))
	{
		return matrix;
	}

	const float sx = std::copysign(uniform, scale.x == 0.0f ? 1.0f : scale.x);
	const float sy = std::copysign(uniform, scale.y == 0.0f ? 1.0f : scale.y);
	const Math::Matrix fixed =
		Math::Matrix::CreateScale(sx, sy, scale.z) *
		Math::Matrix::CreateFromQuaternion(rotation) *
		Math::Matrix::CreateTranslation(translation);
	return static_cast<DirectX::XMMATRIX>(fixed);
}

DirectX::XMMATRIX sys_RenderString2D::ResolveSpriteWorldMatrix(World& world, Entity e, cmp_SpriteRenderer& sr)
{
	DirectX::XMMATRIX w = sr.world;

	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		w = sr.world * static_cast<DirectX::XMMATRIX>(tr->world);
	}

	return ApplySpriteTransformScaleMode(w, sr.transformScaleMode);
}

sys_RenderString2D::NineSliceWorldScale sys_RenderString2D::SplitNineSliceWorldScale(const DirectX::XMMATRIX& world)
{
	NineSliceWorldScale out{};
	out.worldNoXYScale = world;

	Math::Matrix m(world);
	Math::Vector3 scale{};
	Math::Quaternion rotation{};
	Math::Vector3 translation{};
	if (!m.Decompose(scale, rotation, translation))
	{
		return out;
	}

	if (!std::isfinite(scale.x) || !std::isfinite(scale.y))
	{
		return out;
	}

	out.scaleX = std::abs(scale.x);
	out.scaleY = std::abs(scale.y);

	const float signX = (scale.x < 0.0f) ? -1.0f : 1.0f;
	const float signY = (scale.y < 0.0f) ? -1.0f : 1.0f;
	const float zScale = std::isfinite(scale.z) ? scale.z : 1.0f;
	const Math::Matrix noXYScale =
		Math::Matrix::CreateScale(signX, signY, zScale) *
		Math::Matrix::CreateFromQuaternion(rotation) *
		Math::Matrix::CreateTranslation(translation);
	out.worldNoXYScale = static_cast<DirectX::XMMATRIX>(noXYScale);
	return out;
}

void sys_RenderString2D::ClampNineSliceSourceBorders(const Texture& tex, const cmp_SpriteRenderer& sr,
	float& left, float& right, float& top, float& bottom)
{
	uint32_t texW = 0;
	uint32_t texH = 0;
	tex.GetSize(texW, texH);

	left = std::max(0.0f, sr.nineSliceBorder.x);
	right = std::max(0.0f, sr.nineSliceBorder.y);
	top = std::max(0.0f, sr.nineSliceBorder.z);
	bottom = std::max(0.0f, sr.nineSliceBorder.w);

	const float tw = static_cast<float>(texW);
	const float th = static_cast<float>(texH);
	if (tw <= 0.0f || th <= 0.0f)
	{
		left = right = top = bottom = 0.0f;
		return;
	}

	const float minCenterW = (tw > 1.0f) ? 1.0f : 0.0f;
	const float minCenterH = (th > 1.0f) ? 1.0f : 0.0f;
	const float maxBorderSumW = std::max(0.0f, tw - minCenterW);
	const float maxBorderSumH = std::max(0.0f, th - minCenterH);

	if (left + right > maxBorderSumW)
	{
		const float denom = std::max(0.0001f, left + right);
		const float scale = maxBorderSumW / denom;
		left *= scale;
		right *= scale;
	}

	if (top + bottom > maxBorderSumH)
	{
		const float denom = std::max(0.0001f, top + bottom);
		const float scale = maxBorderSumH / denom;
		top *= scale;
		bottom *= scale;
	}
}

void sys_RenderString2D::ClampNineSliceDestinationBorders(const DirectX::XMFLOAT4& outer, const cmp_SpriteRenderer& sr,
	float sourceLeft, float sourceRight, float sourceTop, float sourceBottom,
	float& dstLeft, float& dstRight, float& dstTop, float& dstBottom)
{
	if (sr.useCustomNineSliceDrawBorder)
	{
		dstLeft = std::max(0.0f, sr.nineSliceDrawBorder.x);
		dstRight = std::max(0.0f, sr.nineSliceDrawBorder.y);
		dstTop = std::max(0.0f, sr.nineSliceDrawBorder.z);
		dstBottom = std::max(0.0f, sr.nineSliceDrawBorder.w);
	}
	else
	{
		const float scale = std::max(0.0f, sr.nineSliceBorderScale);
		dstLeft = sourceLeft * scale;
		dstRight = sourceRight * scale;
		dstTop = sourceTop * scale;
		dstBottom = sourceBottom * scale;
	}

	// 外形はTransformの拡縮結果を厳守する。収まらない場合はBorderだけを同比率で縮め、
	// Hover中に中央だけサイズが止まって線に見える状態を作らない。
	const float minCenterW = outer.z >= 1.0f ? 1.0f : 0.0f;
	const float minCenterH = outer.w >= 1.0f ? 1.0f : 0.0f;
	const float maxBorderW = std::max(0.0f, outer.z - minCenterW);
	const float maxBorderH = std::max(0.0f, outer.w - minCenterH);
	const float sumW = dstLeft + dstRight;
	const float sumH = dstTop + dstBottom;
	if (sumW > maxBorderW && sumW > 0.0001f)
	{
		const float fit = maxBorderW / sumW;
		dstLeft *= fit;
		dstRight *= fit;
	}
	if (sumH > maxBorderH && sumH > 0.0001f)
	{
		const float fit = maxBorderH / sumH;
		dstTop *= fit;
		dstBottom *= fit;
	}
}

void sys_RenderString2D::DrawNineSlice(SpriteShader& sprite, const Texture& tex, const cmp_SpriteRenderer& sr,
	const DirectX::XMFLOAT4& outerRect, const DirectX::XMMATRIX& world)
{
	NineSliceWorldScale worldScale = SplitNineSliceWorldScale(world);

	DirectX::XMFLOAT4 scaledOuterRect = outerRect;
	scaledOuterRect.x *= worldScale.scaleX;
	scaledOuterRect.y *= worldScale.scaleY;
	scaledOuterRect.z *= worldScale.scaleX;
	scaledOuterRect.w *= worldScale.scaleY;

	if (scaledOuterRect.z <= 0.0001f || scaledOuterRect.w <= 0.0001f ||
		!std::isfinite(scaledOuterRect.z) || !std::isfinite(scaledOuterRect.w))
	{
		return;
	}

	uint32_t texW = 0;
	uint32_t texH = 0;
	tex.GetSize(texW, texH);
	if (texW == 0 || texH == 0)
	{
		sprite.Draw(tex, &scaledOuterRect, &sr.color, worldScale.worldNoXYScale);
		return;
	}

	float srcLeft = 0.0f;
	float srcRight = 0.0f;
	float srcTop = 0.0f;
	float srcBottom = 0.0f;
	ClampNineSliceSourceBorders(tex, sr, srcLeft, srcRight, srcTop, srcBottom);

	if (srcLeft <= 0.0f && srcRight <= 0.0f && srcTop <= 0.0f && srcBottom <= 0.0f)
	{
		sprite.Draw(tex, &scaledOuterRect, &sr.color, worldScale.worldNoXYScale);
		return;
	}

	float dstLeft = 0.0f;
	float dstRight = 0.0f;
	float dstTop = 0.0f;
	float dstBottom = 0.0f;
	ClampNineSliceDestinationBorders(scaledOuterRect, sr, srcLeft, srcRight, srcTop, srcBottom,
		dstLeft, dstRight, dstTop, dstBottom);

	const float left = scaledOuterRect.x - scaledOuterRect.z * 0.5f;
	const float right = scaledOuterRect.x + scaledOuterRect.z * 0.5f;
	const float top = scaledOuterRect.y + scaledOuterRect.w * 0.5f;
	const float bottom = scaledOuterRect.y - scaledOuterRect.w * 0.5f;

	std::array<float, 4> x{ left, left + dstLeft, right - dstRight, right };
	std::array<float, 4> y{ top, top - dstTop, bottom + dstBottom, bottom };

	const float texWidth = static_cast<float>(texW);
	const float texHeight = static_cast<float>(texH);
	std::array<float, 4> srcX{ 0.0f, srcLeft, texWidth - srcRight, texWidth };
	std::array<float, 4> srcY{ 0.0f, srcTop, texHeight - srcBottom, texHeight };

	// 各セルのUVを半テクセル内側へ入れ、線形補間が隣セルを読むのを防ぐ。
	sprite.SetNineSliceSampling(true);
	for (int row = 0; row < 3; ++row)
	{
		for (int col = 0; col < 3; ++col)
		{
			const float w = x[col + 1] - x[col];
			const float h = y[row] - y[row + 1];
			const float sourceW = srcX[col + 1] - srcX[col];
			const float sourceH = srcY[row + 1] - srcY[row];
			if (w <= 0.0001f || h <= 0.0001f || sourceW <= 0.0001f || sourceH <= 0.0001f) continue;

			float u0 = (srcX[col] + 0.5f) / texWidth;
			float u1 = (srcX[col + 1] - 0.5f) / texWidth;
			float v0 = (srcY[row] + 0.5f) / texHeight;
			float v1 = (srcY[row + 1] - 0.5f) / texHeight;
			if (u0 > u1) u0 = u1 = (srcX[col] + srcX[col + 1]) * 0.5f / texWidth;
			if (v0 > v1) v0 = v1 = (srcY[row] + srcY[row + 1]) * 0.5f / texHeight;

			DirectX::XMFLOAT4 dst{
				(x[col] + x[col + 1]) * 0.5f,
				(y[row] + y[row + 1]) * 0.5f,
				w, h };
			DirectX::XMFLOAT4 uv{ u0, v0, u1, v1 };
			sprite.DrawRegion(tex, &dst, &uv, &sr.color, worldScale.worldNoXYScale);
		}
	}
	sprite.SetNineSliceSampling(false);
}

void sys_RenderString2D::DrawGaugeBar(SpriteShader& sprite, const cmp_SpriteRenderer& sr,
	const DirectX::XMFLOAT4& outerRect, const DirectX::XMMATRIX& world)
{
	const float t = sr.GetNormalizedGaugeValue();

	// TextureなしGaugeBarは、まずsolid背景を描く。Fillより後に描くとゲージを覆ってしまう。
	if (!sr.texture && EnsureWhiteTexture())
	{
		sprite.Draw(s_whiteTexture, &outerRect, &sr.color, world);
	}

	if (sr.gaugeFillTexture || EnsureWhiteTexture())
	{
		const float leftPad = std::clamp(sr.gaugeLeftPadding, 0.0f, outerRect.z);
		const float rightPad = std::clamp(sr.gaugeRightPadding, 0.0f, outerRect.z);
		const float topPad = std::clamp(sr.gaugeTopPadding, 0.0f, outerRect.w);
		const float bottomPad = std::clamp(sr.gaugeBottomPadding, 0.0f, outerRect.w);
		const float areaW = std::max(0.0f, outerRect.z - leftPad - rightPad);
		const float areaH = std::max(0.0f, outerRect.w - topPad - bottomPad);
		const float fillW = areaW * t;
		if (fillW > 0.001f && areaH > 0.001f)
		{
			const float left = outerRect.x - outerRect.z * 0.5f + leftPad;
			const float right = outerRect.x + outerRect.z * 0.5f - rightPad;
			const float fillX = sr.gaugeFillFromLeft
				? left + fillW * 0.5f
				: right - fillW * 0.5f;
			const DirectX::XMFLOAT4 fillRect{
				fillX,
				outerRect.y + (bottomPad - topPad) * 0.5f,
				fillW,
				areaH
			};
			if (sr.gaugeFillTexture)
			{
				const DirectX::XMFLOAT4 uv = sr.gaugeFillFromLeft
					? DirectX::XMFLOAT4{ 0.0f, 0.0f, t, 1.0f }
					: DirectX::XMFLOAT4{ 1.0f - t, 0.0f, 1.0f, 1.0f };
				sprite.DrawRegion(*sr.gaugeFillTexture, &fillRect, &uv, &sr.gaugeFillColor, world);
			}
			else
			{
				sprite.Draw(s_whiteTexture, &fillRect, &sr.gaugeFillColor, world);
			}
		}
	}

	// 枠Textureは最後に重ねる。透明な中央を持つ画像ならFillの上へ自然に合成できる。
	if (sr.texture)
	{
		sprite.Draw(*sr.texture, &outerRect, &sr.color, world);
	}
}

const cmp_CurvedUi2D* sys_RenderString2D::ResolveCurve(World& world, Entity e)
{
	const auto* curve = world.Get<cmp_CurvedUi2D>(e);
	if (!curve || !curve->enabled) return nullptr;
	return curve;
}

const cmp_CurvedUi2D* sys_RenderString2D::ResolveGeometryCurve(World& world, Entity e)
{
	const cmp_CurvedUi2D* curve = ResolveCurve(world, e);
	if (!curve || curve->useOffscreenWarp) return nullptr;
	return curve;
}

HRShader::CurvedUiSurface& sys_RenderString2D::GetCurvedUiSurface()
{
	static HRShader::CurvedUiSurface surface;
	return surface;
}

HRShader::CurvedUiSurface::WarpParams sys_RenderString2D::BuildWarpParams(const cmp_CurvedUi2D& curve)
{
	HRShader::CurvedUiSurface::WarpParams p{};
	p.centerX = curve.centerX;
	p.curveDepth = curve.curveDepth;
	p.halfWidth = curve.halfWidth;
	p.curveSkew = curve.curveSkew;
	p.linearRise = curve.linearRise;
	p.waveAmplitude = curve.waveAmplitude;
	p.waveFrequency = curve.waveFrequency;
	p.wavePhase = curve.wavePhase;
	p.anchorY = curve.warpAnchorY;

	// 太さはここでは効かせない。
	// シェーダーの太さは「列ごとの縦スケール」なので、掛けると帯だけでなく
	// 文字まで縦に伸びて読みにくくなる。帯のテーパーと文字の拡大は頂点側の担当。
	p.thicknessLeft = 1.0f;
	p.thicknessRight = 1.0f;
	p.thicknessPower = 1.0f;
	p.waistDepth = 0.0f;
	p.waistPosition = 0.5f;
	p.waistWidth = 1.0f;
	p.thicknessWave = 0.0f;
	p.thicknessWaveFrequency = 0.0f;
	p.thicknessWavePhase = 0.0f;
	p.thicknessAnchor = 0.0f;
	return p;
}

void sys_RenderString2D::CurvedTextContext::ApplyToRect(DirectX::XMFLOAT4& rect) const
{
	if (scale == 1.0f) return;
	rect.x = anchorX + (rect.x - anchorX) * scale;
	rect.y = anchorY + (rect.y - anchorY) * scale;
	rect.z *= scale;
	rect.w *= scale;
}

DirectX::XMMATRIX sys_RenderString2D::CurvedTextContext::BuildWorld(const DirectX::XMFLOAT4& rect) const
{
	return curve
		? curve->BuildMatrix(rect.x, rect.y)
		: DirectX::XMMatrixIdentity();
}

DirectX::XMFLOAT2 sys_RenderString2D::LocalToGamePoint(const DirectX::XMMATRIX& world, float lx, float ly)
{
	const DirectX::XMVECTOR p = DirectX::XMVector3TransformCoord(
		DirectX::XMVectorSet(lx, ly, 0.0f, 1.0f), world);
	DirectX::XMFLOAT3 out{};
	DirectX::XMStoreFloat3(&out, p);
	return DirectX::XMFLOAT2{ out.x, out.y };
}

void sys_RenderString2D::DrawCurvedSprite(
	SpriteShader& sprite,
	const Texture& tex,
	cmp_SpriteRenderer& sr,
	const DirectX::XMFLOAT4& rect,
	const DirectX::XMMATRIX& world,
	const cmp_CurvedUi2D& curve,
	bool applyDisplacement)
{
	// Transform Scaleを行列から外し、スライスの寸法側へ畳んでおく。
	// 非等倍スケールのまま回すとスライスが平行四辺形に歪むため、
	// NineSliceと同じく「回転と平行移動だけの行列」で描く。
	const NineSliceWorldScale worldScale = SplitNineSliceWorldScale(world);
	const float scaleX = (std::abs(worldScale.scaleX) > 0.0001f) ? worldScale.scaleX : 1.0f;
	const float scaleY = (std::abs(worldScale.scaleY) > 0.0001f) ? worldScale.scaleY : 1.0f;

	const int slices = curve.SliceCountSafe();
	const float scaledWidth = rect.z * scaleX;
	const float scaledHeight = rect.w * scaleY;
	const float sliceWidth = scaledWidth / static_cast<float>(slices);
	const float left = rect.x * scaleX - scaledWidth * 0.5f;
	const float centerY = rect.y * scaleY;

	for (int i = 0; i < slices; ++i)
	{
		const float u0 = static_cast<float>(i) / static_cast<float>(slices);
		const float u1 = static_cast<float>(i + 1) / static_cast<float>(slices);

		DirectX::XMFLOAT4 sliceRect{};
		sliceRect.x = left + sliceWidth * (static_cast<float>(i) + 0.5f);
		sliceRect.y = centerY;
		// 継ぎ目に隙間が出ないよう、隣とわずかに重ねる。
		sliceRect.z = sliceWidth * 1.02f;
		sliceRect.w = scaledHeight;

		// 太さは曲線と同じ2D空間のX座標で決めるので、
		// 先にスライス中心を2Dへ移してから高さを縮める。
		const DirectX::XMFLOAT2 gamePoint =
			LocalToGamePoint(worldScale.worldNoXYScale, sliceRect.x, sliceRect.y);

		const float thickness = curve.ResolveThickness(gamePoint.x);
		const float thinHeight = scaledHeight * thickness;
		// 細らせた分どちらの辺を残すか。0で中心、-1で上端、+1で下端。
		sliceRect.y += (scaledHeight - thinHeight) * 0.5f * curve.thicknessAnchor;
		sliceRect.w = thinHeight;

		if (std::abs(sliceRect.w) <= 0.0001f) continue;

		const DirectX::XMMATRIX sliceWorld = applyDisplacement
			? (worldScale.worldNoXYScale * curve.BuildMatrix(gamePoint.x, gamePoint.y))
			: worldScale.worldNoXYScale;

		DirectX::XMFLOAT4 uv{ u0, 0.0f, u1, 1.0f };
		sprite.DrawRegion(tex, &sliceRect, &uv, &sr.color, sliceWorld);
	}
}

void sys_RenderString2D::DrawOneSprite(World& world, SpriteShader& sprite, DrawItem& item)
{
	cmp_SpriteRenderer* sr = item.sprite;
	if (!sr || !sr->enabled) return;
	const bool isGauge = sr->drawMode == static_cast<int>(cmp_SpriteRenderer::DrawMode::GaugeBar);
	if (!sr->texture && !isGauge) return;

	DirectX::XMFLOAT4 rect{};
	const DirectX::XMFLOAT4* rectPtr = sr->GetEffectiveRect(rect) ? &rect : nullptr;
	const DirectX::XMMATRIX w = ResolveSpriteWorldMatrix(world, item.e, *sr);

	// 曲線指定がある通常描画の画像はスライスして太さを付ける。
	// 曲げるかどうかは方式で変わるが、太さは常に頂点側で作る。
	// NineSlice / GaugeBar は分割の意味が変わるため、従来どおり描く。
	if (const cmp_CurvedUi2D* curve = ResolveCurve(world, item.e))
	{
		if (rectPtr && sr->texture &&
			sr->drawMode == static_cast<int>(cmp_SpriteRenderer::DrawMode::Normal))
		{
			DrawCurvedSprite(sprite, *sr->texture, *sr, *rectPtr, w, *curve,
				!curve->useOffscreenWarp);
			return;
		}
	}

	if (rectPtr && sr->drawMode == static_cast<int>(cmp_SpriteRenderer::DrawMode::GaugeBar))
	{
		DrawGaugeBar(sprite, *sr, *rectPtr, w);
	}
	else if (rectPtr && sr->drawMode == static_cast<int>(cmp_SpriteRenderer::DrawMode::NineSlice))
	{
		DrawNineSlice(sprite, *sr->texture, *sr, *rectPtr, w);
	}
	else
	{
		sprite.Draw(*sr->texture, rectPtr, &sr->color, w);
	}
}

ImVec2 sys_RenderString2D::MeasureGlyph(ImFont* font, float atlasFontSize, float drawScale, const std::string& bytes)
{
	if (!font) return ImVec2(0.0f, atlasFontSize * drawScale);
	const float safeAtlasSize = std::max(1.0f, atlasFontSize);
	const float safeScale = std::max(0.0001f, drawScale);
	const char* b = bytes.c_str();
	const char* e = b + bytes.size();
	// CalcTextSizeA も Dear ImGui 1.92+ ではサイズごとのBakeを起こすため、
	// 必ず安全な atlasFontSize だけで測り、最後に拡縮する。
	ImVec2 s = font->CalcTextSizeA(safeAtlasSize, FLT_MAX, 0.0f, b, e);
	if (bytes == " ") s.x = std::max(s.x, safeAtlasSize * 0.33f);
	if (bytes == "\t") s.x = std::max(s.x, safeAtlasSize * 1.25f);
	if (s.y <= 0.0f) s.y = safeAtlasSize;
	s.x *= safeScale;
	s.y *= safeScale;
	return s;
}

bool sys_RenderString2D::BuildGlyphLayout(
	cmp_StringRender& text,
	std::vector<GlyphDraw>& glyphs,
	ImVec2& totalSize)
{
	glyphs.clear();
	totalSize = ImVec2(0.0f, 0.0f);

	const auto chars = cmp_StringRender::SplitUtf8Text(text.text);
	if (chars.empty()) return false;

	float x = 0.0f;
	float y = 0.0f;
	float lineHeight = std::max(1.0f, text.fontSize);
	float maxWidth = 0.0f;
	text.m_editorLastFontLoadFailed = false;

	for (int i = 0; i < static_cast<int>(chars.size()); ++i)
	{
		const auto& ch = chars[i];
		if (ch.bytes == "\r") continue;
		if (ch.bytes == "\n")
		{
			maxWidth = std::max(maxWidth, x);
			y += lineHeight;
			x = 0.0f;
			lineHeight = std::max(1.0f, text.fontSize);
			continue;
		}

		cmp_StringRender::ResolvedStyle style = text.ResolveStyleAt(i);
		const float fontSize = std::max(1.0f, style.fontSize);
		const float requestedAtlasFontSize = GetStableAtlasFontSize(text, style.fontPath, fontSize);
		ImFont* font = ResolveFontForPath(text, style.fontPath, requestedAtlasFontSize);
		if (!font) font = GetDefaultFontSafe();
		if (!font) continue;

		// カスタムフォントがまだロード待ちの間にdefault fontへ戻る場合でも、
		// StringRenderは固定Bakeサイズを使う。ImGuiウィンドウの現在スケールに依存させると、
		// 起動直後やEditor表示切替時に文字が急に大きく/粗くなる。
		const float atlasFontSize = requestedAtlasFontSize;
		const float atlasScale = fontSize / std::max(1.0f, atlasFontSize);

		ImVec2 size = MeasureGlyph(font, atlasFontSize, atlasScale, ch.bytes);
		if (text.wrapWidth > 1.0f && x > 0.0f && x + size.x > text.wrapWidth)
		{
			maxWidth = std::max(maxWidth, x);
			y += lineHeight;
			x = 0.0f;
			lineHeight = std::max(1.0f, size.y);
		}

		GlyphDraw g;
		g.bytes = ch.bytes;
		g.codepoint = DecodeUtf8Codepoint(ch.bytes);
		PrimeGlyphForAtlas(font, atlasFontSize, g.codepoint);
		g.font = font;
		g.fontSize = fontSize;
		g.atlasFontSize = atlasFontSize;
		g.atlasScale = atlasScale;
		g.pos = ImVec2(x, y);
		g.size = size;
		g.style = std::move(style);
		glyphs.push_back(std::move(g));

		x += size.x;
		lineHeight = std::max(lineHeight, size.y);
	}

	maxWidth = std::max(maxWidth, x);
	totalSize = ImVec2(maxWidth, y + lineHeight);
	return !glyphs.empty();
}

uint64_t sys_RenderString2D::HashBytes(uint64_t h, const void* data, size_t size)
{
	const auto* p = static_cast<const unsigned char*>(data);
	for (size_t i = 0; i < size; ++i) { h ^= p[i]; h *= 1099511628211ull; }
	return h;
}

template<class T>
uint64_t sys_RenderString2D::HashValue(uint64_t h, const T& v)
{ return HashBytes(h, &v, sizeof(T)); }

uint64_t sys_RenderString2D::HashString(uint64_t h, const std::string& v)
{ h = HashValue(h, v.size()); return HashBytes(h, v.data(), v.size()); }

uint64_t sys_RenderString2D::GeometryKeyOf(const cmp_StringRender& t)
{
	uint64_t h = 1469598103934665603ull;
	h = HashString(h, t.text);
	h = HashString(h, t.fontPath);
	h = HashValue(h, t.fontSize);
	h = HashValue(h, t.wrapWidth);
	h = HashValue(h, t.highQualityLargeText);
	h = HashValue(h, t.fontBakeScale);
	h = HashValue(h, t.maxFontBakeSize);
	h = HashValue(h, Sprite2DCanvas::Scale());
	// フォントが読み込まれた・増えた時は並べ直す（代わりのフォントから本来のフォントへ）。
	h = HashValue(h, RuntimeFontManager::Instance().GetCachedFontCount());
	h = HashValue(h, RuntimeFontManager::Instance().GetPendingFontCount());
	return h;
}

uint64_t sys_RenderString2D::StyleKeyOf(const cmp_StringRender& t)
{
	uint64_t h = 1469598103934665603ull;
	h = HashValue(h, t.color);
	h = HashValue(h, t.gradient);
	h = HashValue(h, t.gradientLeft);
	h = HashValue(h, t.gradientRight);
	h = HashValue(h, t.gradientStrength);
	h = HashValue(h, t.gradientAngleDeg);
	h = HashValue(h, t.gradientRangePx);
	h = HashValue(h, t.gradientOffset);
	h = HashValue(h, t.gradientAnimate);
	h = HashValue(h, t.gradientAnimSpeed);
	h = HashValue(h, t.gradientColors.size());
	for (const auto& c : t.gradientColors) h = HashValue(h, c);
	return h;
}

const sys_RenderString2D::LayoutCacheEntry* sys_RenderString2D::GetGlyphLayout(const World& world, Entity e, cmp_StringRender& text)
{
	// 遷移用の World など、別の World の同じ番号の Entity と混ざらないよう World も鍵に入れる。
	const uint64_t key = (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&world)) << 24) ^ static_cast<uint64_t>(e.index);
	LayoutCacheEntry& entry = s_layoutCache[key];
	entry.lastUsedFrame = s_layoutFrame;

	// 範囲ごとの装飾がある文字列は、文字ごとにスタイルが違うので毎回並べる（数は少ない）。
	const bool perGlyphStyle = text.richTextEnabled && !text.richSpans.empty();
	const uint64_t geometryKey = GeometryKeyOf(text);
	const uint64_t styleKey = StyleKeyOf(text);
	if (perGlyphStyle || !entry.valid || entry.world != &world || entry.generation != e.generation || entry.geometryKey != geometryKey)
	{
		entry.world = &world;
		entry.generation = e.generation;
		entry.geometryKey = geometryKey;
		entry.styleKey = styleKey;
		entry.valid = BuildGlyphLayout(text, entry.glyphs, entry.size);
		if (perGlyphStyle) entry.geometryKey = 0; // 次も並べ直す
	}
	else if (entry.styleKey != styleKey)
	{
		entry.styleKey = styleKey;
		const cmp_StringRender::ResolvedStyle style = text.ResolveStyleAt(0);
		for (auto& g : entry.glyphs) g.style = style;
	}
	return entry.valid ? &entry : nullptr;
}

void sys_RenderString2D::PruneGlyphLayoutCache()
{
	++s_layoutFrame;
	if ((s_layoutFrame % 300) != 0) return;
	for (auto it = s_layoutCache.begin(); it != s_layoutCache.end();)
	{
		if (s_layoutFrame - it->second.lastUsedFrame > 600) it = s_layoutCache.erase(it);
		else ++it;
	}
}

void sys_RenderString2D::DrawSolidRect(SpriteShader& sprite, const DirectX::XMFLOAT4& rect, const DirectX::XMFLOAT4& color,
	const CurvedTextContext* ctx)
{
	if (!EnsureWhiteTexture()) return;

	DirectX::XMFLOAT4 shaped = rect;
	if (!ctx)
	{
		sprite.Draw(s_whiteTexture, &shaped, &color, DirectX::XMMatrixIdentity());
		return;
	}

	ctx->ApplyToRect(shaped);
	if (!ctx->curve)
	{
		sprite.Draw(s_whiteTexture, &shaped, &color, ctx->BuildWorld(shaped));
		return;
	}

	// 下線や文字背景も帯と同じように切って曲げる。
	const int slices = ctx->curve->ResolveTextSliceCount(shaped.z);
	const float sliceWidth = shaped.z / static_cast<float>(slices);
	const float left = shaped.x - shaped.z * 0.5f;
	for (int i = 0; i < slices; ++i)
	{
		DirectX::XMFLOAT4 part = shaped;
		part.x = left + sliceWidth * (static_cast<float>(i) + 0.5f);
		part.z = sliceWidth * 1.02f;
		sprite.Draw(s_whiteTexture, &part, &color, ctx->BuildWorld(part));
	}
}

void sys_RenderString2D::DrawGlyphSprite(
	SpriteShader& sprite,
	const GlyphDraw& glyph,
	float originLeft,
	float originTop,
	float addX,
	float addY,
	const DirectX::XMFLOAT4& color,
	float sliceLocalX0,
	float sliceLocalX1,
	const CurvedTextContext* ctx)
{
	if (!glyph.font) return;
	if (!s_fontAtlasTexture.GetResource()) return;
	if (glyph.codepoint == 0) return;

	const FontGlyphLookup lookup = LookupFontGlyph(glyph.font, glyph.atlasFontSize, glyph.atlasScale, glyph.codepoint);
	const ImFontGlyph* gg = lookup.glyph;
	if (!gg) return;

	const float fontScale = lookup.scale;
	const float glyphLeft = glyph.pos.x + gg->X0 * fontScale;
	const float glyphTop = glyph.pos.y + gg->Y0 * fontScale;
	const float glyphRight = glyph.pos.x + gg->X1 * fontScale;
	const float glyphBottom = glyph.pos.y + gg->Y1 * fontScale;

	float x0 = std::max(glyphLeft, sliceLocalX0);
	float x1 = std::min(glyphRight, sliceLocalX1);
	const float y0 = glyphTop;
	const float y1 = glyphBottom;

	if (x1 <= x0 || y1 <= y0) return;
	if (gg->U1 <= gg->U0 || gg->V1 <= gg->V0) return;

	const float invGlyphW = 1.0f / std::max(0.0001f, glyphRight - glyphLeft);
	const float u0 = gg->U0 + (x0 - glyphLeft) * invGlyphW * (gg->U1 - gg->U0);
	const float u1 = gg->U0 + (x1 - glyphLeft) * invGlyphW * (gg->U1 - gg->U0);

	DirectX::XMFLOAT4 rect{};
	rect.x = originLeft + (x0 + x1) * 0.5f + addX;
	rect.y = originTop - (y0 + y1) * 0.5f + addY;
	rect.z = x1 - x0;
	rect.w = y1 - y0;

	DirectX::XMFLOAT4 uv{ u0, gg->V0, u1, gg->V1 };
	// 文字列単位の倍率を先に矩形へ畳んでから、その中心で回して弧へ乗せる。
	DirectX::XMMATRIX world = DirectX::XMMatrixIdentity();
	if (ctx)
	{
		ctx->ApplyToRect(rect);
		world = ctx->BuildWorld(rect);
	}
	sprite.DrawRegion(s_fontAtlasTexture, &rect, &uv, &color, world);
}

void sys_RenderString2D::DrawCurvedGlyph(
	SpriteShader& sprite,
	const GlyphDraw& glyph,
	float originLeft,
	float originTop,
	float addX,
	float addY,
	const DirectX::XMFLOAT4& color,
	const CurvedTextContext* ctx)
{
	if (!ctx || !ctx->curve)
	{
		DrawGlyphSprite(sprite, glyph, originLeft, originTop, addX, addY, color, -FLT_MAX, FLT_MAX, ctx);
		return;
	}

	// 拡縮後の見た目の幅で刻み数を決める。小さい字を無駄に割らない。
	const float shownWidth = glyph.size.x * ctx->scale;
	const int slices = ctx->curve->ResolveTextSliceCount(shownWidth);
	if (slices <= 1)
	{
		DrawGlyphSprite(sprite, glyph, originLeft, originTop, addX, addY, color, -FLT_MAX, FLT_MAX, ctx);
		return;
	}

	for (int i = 0; i < slices; ++i)
	{
		const float x0 = glyph.pos.x + glyph.size.x * static_cast<float>(i) / static_cast<float>(slices);
		const float x1 = glyph.pos.x + glyph.size.x * static_cast<float>(i + 1) / static_cast<float>(slices);
		DrawGlyphSprite(sprite, glyph, originLeft, originTop, addX, addY, color, x0, x1, ctx);
	}
}

void sys_RenderString2D::DrawGradientGlyphSlices(
	SpriteShader& sprite,
	const GlyphDraw& glyph,
	const ImVec2& totalSize,
	float originLeft,
	float originTop,
	float timeSeconds,
	float opacity,
	const CurvedTextContext* ctx)
{
	// 曲線がある時は、色の変化より曲がりの滑らかさに合わせて刻む。
	const int sliceCount = (ctx && ctx->curve)
		? std::max(ctx->curve->ResolveTextSliceCount(glyph.size.x * ctx->scale),
			std::clamp(static_cast<int>(glyph.size.x / 6.0f) + 1, 2, 12))
		: std::clamp(static_cast<int>(glyph.size.x / 6.0f) + 1, 2, 12);
	for (int si = 0; si < sliceCount; ++si)
	{
		const float x0Local = glyph.pos.x + glyph.size.x * static_cast<float>(si) / static_cast<float>(sliceCount);
		const float x1Local = glyph.pos.x + glyph.size.x * static_cast<float>(si + 1) / static_cast<float>(sliceCount);
		const float sampleX = (x0Local + x1Local) * 0.5f;
		const float sampleY = glyph.pos.y + glyph.size.y * 0.5f;
		const DirectX::XMFLOAT4 color = ApplyOpacity(ResolveGlyphColorAt(glyph, totalSize, sampleX, sampleY, timeSeconds), opacity);
		DrawGlyphSprite(sprite, glyph, originLeft, originTop, 0.0f, 0.0f, color, x0Local, x1Local, ctx);
	}
}

void sys_RenderString2D::DrawOneString(World& world, SpriteShader& sprite, DrawItem& item)
{
	cmp_StringRender* textPtr = item.str;
	if (!textPtr || !textPtr->enabled || textPtr->text.empty()) return;
	if (textPtr->displayAlpha <= 0.0001f) return;
	if (!ImGui::GetCurrentContext()) return;

	cmp_StringRender& text = *textPtr;

	// RequestFontでフォントが追加される可能性があるため、レイアウト構築後にアトラスを作る。
	const LayoutCacheEntry* layout = GetGlyphLayout(world, item.e, text);
	if (!layout) return;
	const std::vector<GlyphDraw>& glyphs = layout->glyphs;
	const ImVec2 totalSize = layout->size;
	if (!EnsureFontAtlasTexture(false)) return;

	const DirectX::XMFLOAT2 gamePos = ResolveGamePosition(world, item.e, text);
	const DirectX::XMFLOAT2 pivot = ResolvePivot(text);

	const float originLeft = gamePos.x - totalSize.x * pivot.x;
	const float originTop = gamePos.y + totalSize.y * pivot.y;
	const float bgPad = 2.0f;
	const float underlineThickness = std::max(1.0f, 1.5f);
	const float timeSeconds = ImGui::GetCurrentContext() ? static_cast<float>(ImGui::GetTime()) : 0.0f;
	// 太さは文字列の基準点で一度だけ評価する。名前が左へ滑れば太く、右へ滑れば細くなる。
	//
	// 曲げるのは方式によって担当が変わるが、文字を大きくするのは常に頂点側で行う。
	// オフスクリーンの歪みは列ごとの縦方向スケールなので、縦に伸びるだけで
	// 「左が太い」にはならない。横も含めて大きくするにはここで拡縮しておく必要がある。
	CurvedTextContext curveContext{};
	curveContext.curve = ResolveGeometryCurve(world, item.e);
	curveContext.anchorX = gamePos.x;
	curveContext.anchorY = gamePos.y;
	const cmp_CurvedUi2D* sizeSource = ResolveCurve(world, item.e);
	curveContext.scale = sizeSource ? sizeSource->ResolveTextScale(gamePos.x) : 1.0f;
	const CurvedTextContext* ctx =
		(curveContext.curve || curveContext.scale != 1.0f) ? &curveContext : nullptr;

	for (const auto& glyph : glyphs)
	{
		if (!glyph.style.background) continue;
		DirectX::XMFLOAT4 rect{};
		rect.x = originLeft + glyph.pos.x + glyph.size.x * 0.5f;
		rect.y = originTop - (glyph.pos.y + glyph.size.y * 0.5f);
		rect.z = glyph.size.x + bgPad * 2.0f;
		rect.w = glyph.size.y + bgPad;
		DrawSolidRect(sprite, rect, ApplyOpacity(glyph.style.backgroundColor, text.displayAlpha), ctx);
	}

	if (text.shadow)
	{
		for (const auto& glyph : glyphs)
		{
			DrawCurvedGlyph(sprite, glyph, originLeft, originTop, text.shadowOffset.x, -text.shadowOffset.y,
				ApplyOpacity(text.shadowColor, text.displayAlpha), ctx);
		}
	}

	for (const auto& glyph : glyphs)
	{
		DirectX::XMFLOAT4 centerColor = glyph.style.color;
		if (glyph.style.gradient)
		{
			DrawGradientGlyphSlices(sprite, glyph, totalSize, originLeft, originTop, timeSeconds, text.displayAlpha, ctx);
			centerColor = ResolveGlyphColorAt(
				glyph,
				totalSize,
				glyph.pos.x + glyph.size.x * 0.5f,
				glyph.pos.y + glyph.size.y * 0.5f,
				timeSeconds);
		}
		else
		{
			DrawCurvedGlyph(sprite, glyph, originLeft, originTop, 0.0f, 0.0f,
				ApplyOpacity(centerColor, text.displayAlpha), ctx);
		}

		if (glyph.style.underline)
		{
			DirectX::XMFLOAT4 rect{};
			rect.x = originLeft + glyph.pos.x + glyph.size.x * 0.5f;
			rect.y = originTop - (glyph.pos.y + glyph.size.y - std::max(1.0f, glyph.fontSize * 0.08f));
			rect.z = glyph.size.x;
			rect.w = underlineThickness;
			DrawSolidRect(sprite, rect, ApplyOpacity(centerColor, text.displayAlpha), ctx);
		}
	}
}

void sys_RenderString2D::DrawDebugWindow(size_t stringCount, size_t spriteCount)
{
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	ImGui::Begin("デバッグ###Debug");
	ImGui::Separator();
	if (ImGui::CollapsingHeader("共通2Dレイヤー###Common 2D Layer", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("共通2Dレイヤーのデバッグを表示###Show Common 2D Layer debug", &s_debugWindow);
		ImGui::Text("SpriteRenderer数: %d", static_cast<int>(spriteCount));
		ImGui::Text("StringRender数: %d", static_cast<int>(stringCount));
		if (s_debugWindow)
		{
			ImGui::Text("フォントキャッシュ: %d", RuntimeFontManager::Instance().GetCachedFontCount());
			ImGui::Text("フォントアトラス: %dx%d", s_fontAtlasWidth, s_fontAtlasHeight);
			ImGui::TextDisabled("SpriteRendererとStringRenderは同じLayerを共有します。小さいLayerから先に描画します。");
		}
	}
	ImGui::End();
}

SystemPhaseMask sys_RenderString2D::GetPhaseMask() const
{
	return PhaseBit(SystemPhase::Update) |
		PhaseBit(SystemPhase::EditorPreview) |
		PhaseBit(SystemPhase::Sprite2D) |
		PhaseBit(SystemPhase::ExportToEditor);
}

void sys_RenderString2D::PrepareStringRenderResources(World& world)
{
	// Scene JSON復元中のdt=0 Updateはリソース生成フェーズではない。
	// ここでFontAtlasを作るとSceneManagerのUploadBatchへImGuiの動的Atlas更新が混ざり、
	// scn_Settingのように文字種が増えるSceneでUpload fenceが完了しなくなる。
	if (world.IsInitializationPass() || !ImGui::GetCurrentContext()) return;

	Dx12Device& dev = Dx12Device::Instance();
	if (SceneManager::Instance().IsSceneResourceMutationInProgress() ||
		dev.IsUploadBatchActive() ||
		dev.GetUploadCmdListIfOpen() != nullptr ||
		dev.IsFrameCommandListOpen())
	{
		return;
	}

	// StringRender は Sprite2D パスで描くが、DX12 Texture の作成は
	// 描画CommandListを開く前だけで行う必要がある。

	bool hasString = false;
	bool requestedRuntimeFont = false;
	PruneGlyphLayoutCache();

	Debug::CpuScope layoutScope("StringRender/GlyphLayout");
	world.View<cmp_StringRender>([&](Entity e, cmp_StringRender& sr)
		{
			if (!sr.enabled || sr.text.empty()) return;
			hasString = true;
			if (!sr.fontPath.empty()) requestedRuntimeFont = true;
			// 並べる時に使う文字をアトラスへ載せる（変わった文字列だけ並べ直す）。
			GetGlyphLayout(world, e, sr);
		});

	if (!hasString) return;

	// BuildGlyphLayout内のRequestFontで、初めて使うカスタムフォントがpendingに入る。
	// Application側の ImGuiManager::Update() はこの前に終わっているため、
	// ここで一度だけpendingを処理し、初回Editor表示でも可能なら本来のフォントで描く。
	// ここはImGui::NewFrame()前なので AddFont しても FontAtlas locked にならない。
	if (requestedRuntimeFont && RuntimeFontManager::Instance().GetPendingFontCount() > 0)
	{
		RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();

		// 実フォントがロードされた後のglyph/UVを先にBakeし直す。
		world.View<cmp_StringRender>([&](Entity e, cmp_StringRender& sr)
			{
				if (!sr.enabled || sr.text.empty()) return;
				GetGlyphLayout(world, e, sr);
			});
	}

	EnsureWhiteTexture();

	// FontAtlas用GPU Textureの作成は Update / EditorPreview 側で行う。
	// どちらも Application::Execute() の BeginFrame 前に走るため、
	// メイン描画CommandListはまだ開いていない。ここで作っておかないと、
	// DrawSprite2D中は安全上アップロード禁止なので初回Editor状態で文字が出ない。
	EnsureFontAtlasTexture(true);
}

void sys_RenderString2D::Update(World& world, float dt)
{
	world.View<cmp_StringRender>([&](Entity, cmp_StringRender& sr)
		{
			sr.UpdateFade(dt);
		});

	PrepareStringRenderResources(world);
}

void sys_RenderString2D::EditorPreview(World& world, float /*dt*/)
{
	// Edit中はUpdateが止まるため、起動直後のEditor状態ではこちらで
	// StringRender用FontAtlasを準備する。Fadeは進めない。
	PrepareStringRenderResources(world);
}

void sys_RenderString2D::DrawSprite2D(World& world)
{
	std::vector<DrawItem> list;
	list.reserve(256);

	int order = 0;
	size_t spriteCount = 0;
	size_t stringCount = 0;

	world.View<cmp_SpriteRenderer>([&](Entity e, cmp_SpriteRenderer& sr)
		{
			if (sr.enabled && sr.texture)
			{
				DrawItem item{};
				item.layer = sr.layer;
				item.order = order;
				item.e = e;
				item.kind = DrawKind::Sprite;
				item.sprite = &sr;
				list.push_back(item);
				++spriteCount;
			}
			++order;
		});

	world.View<cmp_StringRender>([&](Entity e, cmp_StringRender& sr)
		{
			if (sr.enabled && !sr.text.empty())
			{
				DrawItem item{};
				item.layer = sr.layer;
				item.order = order;
				item.e = e;
				item.kind = DrawKind::String;
				item.str = &sr;
				list.push_back(item);
				++stringCount;
			}
			++order;
		});

	std::stable_sort(list.begin(), list.end(),
		[](const DrawItem& a, const DrawItem& b)
		{
			if (a.layer != b.layer) return a.layer < b.layer;
			if (a.kind != b.kind)
			{
				// 同じLayerなら従来のUI感覚に近いよう、画像→文字の順にする。
				return static_cast<int>(a.kind) < static_cast<int>(b.kind);
			}
			return a.order < b.order;
		});

	SpriteShader& sprite = ShaderManager::Instance().Sprite2D();

	// オフスクリーンで歪める対象を拾い分ける。
	const cmp_CurvedUi2D* warpConfig = nullptr;
	int warpLayer = 0;
	size_t warpCount = 0;
	for (const auto& item : list)
	{
		const cmp_CurvedUi2D* curve = ResolveCurve(world, item.e);
		if (!curve || !curve->useOffscreenWarp) continue;
		if (!warpConfig || item.layer < warpLayer)
		{
			warpConfig = curve;
			warpLayer = item.layer;
		}
		++warpCount;
	}

	auto drawItem = [&](DrawItem& item)
	{
		const bool clipped = sys_ScrollView2D::PushEntityClip(world, item.e);
		if (item.kind == DrawKind::Sprite)
		{
			DrawOneSprite(world, sprite, item);
		}
		else
		{
			DrawOneString(world, sprite, item);
		}
		if (clipped) sys_ScrollView2D::PopEntityClip();
	};

	auto isWarpTarget = [&](const DrawItem& item)
	{
		const cmp_CurvedUi2D* curve = ResolveCurve(world, item.e);
		return curve && curve->useOffscreenWarp;
	};

	if (warpCount == 0 || !warpConfig)
	{
		for (auto& item : list) drawItem(item);
		return;
	}

	// 対象のうち一番下のLayerの位置で合成する。
	// まとめて最後に描くと、本来より前に出てしまうものが出るため。
	for (auto& item : list)
	{
		if (item.layer >= warpLayer) break;
		if (!isWarpTarget(item)) drawItem(item);
	}

	HRShader::CurvedUiSurface& surface = GetCurvedUiSurface();
	const bool offscreen =
		surface.EnsureReady(Dx12Device::Instance().GetWidth(), Dx12Device::Instance().GetHeight()) &&
		surface.Begin();

	for (auto& item : list)
	{
		if (isWarpTarget(item)) drawItem(item);
	}

	if (offscreen)
	{
		surface.Composite(BuildWarpParams(*warpConfig));
	}

	for (auto& item : list)
	{
		if (item.layer < warpLayer) continue;
		if (!isWarpTarget(item)) drawItem(item);
	}
}

void sys_RenderString2D::ExportToEditor(World& world)
{
	if (EditorRuntimeState::IsPlayMode()) return;
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;
	size_t stringCount = 0;
	size_t spriteCount = 0;
	world.View<cmp_StringRender>([&](Entity, cmp_StringRender& sr)
		{
			if (sr.enabled && !sr.text.empty()) ++stringCount;
		});
	world.View<cmp_SpriteRenderer>([&](Entity, cmp_SpriteRenderer& sr)
		{
			if (sr.enabled && sr.texture) ++spriteCount;
		});
	DrawDebugWindow(stringCount, spriteCount);
}

} // namespace ECS

namespace HRGen_sys_RenderString2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_RenderString2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_RenderString2D>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_RenderString2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_RenderString2D, 509, &HRGen_sys_RenderString2D::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_RenderString2D, &HRGen_sys_RenderString2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_RenderString2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_RenderString2D::kTypeKey);
		host.Log(message.c_str());
	}
}
