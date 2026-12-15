#pragma once

#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/ShaderManager.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Shader/CurvedUiSurface/CurvedUiSurface.h"

namespace ECS
{
	struct cmp_CurvedUi2D;

	class sys_RenderString2D : public ISystem
	{
		enum class DrawKind : int
		{
			Sprite = 0,
			String = 1,
		};

		struct DrawItem
		{
			int layer = 0;
			int order = 0;
			Entity e{};
			DrawKind kind = DrawKind::String;
			cmp_StringRender* str = nullptr;
			cmp_SpriteRenderer* sprite = nullptr;
		};

		struct GlyphDraw
		{
			std::string bytes;
			uint32_t codepoint = 0;
			ImFont* font = nullptr;
			float fontSize = 16.0f;       // 画面上で描きたい最終サイズ。
			float atlasFontSize = 16.0f;  // FontAtlas上で実際にBake済みの安全なサイズ。
			float atlasScale = 1.0f;      // fontSize / atlasFontSize。サイズ変更はAtlas再生成ではなく矩形拡縮で行う。
			ImVec2 pos{ 0.0f, 0.0f };   // 文字列左上基準。Yは下方向。
			ImVec2 size{ 0.0f, 0.0f };  // レイアウト上の占有サイズ。
			cmp_StringRender::ResolvedStyle style;
		};

		struct NineSliceWorldScale
		{
			DirectX::XMMATRIX worldNoXYScale = DirectX::XMMatrixIdentity();
			float scaleX = 1.0f;
			float scaleY = 1.0f;
		};

		static inline bool s_debugWindow = false;
		static inline Texture s_fontAtlasTexture;
		static inline int s_fontAtlasWidth = 0;
		static inline int s_fontAtlasHeight = 0;
		static inline int s_fontAtlasCachedFontCount = -1;
		static inline bool s_forceFontAtlasRebuild = false;
		// 前回 GPU へ送ったアトラスの中身。新しい文字が増えた時に、変わった行だけを送るのに使う。
		static inline std::vector<unsigned char> s_fontAtlasUploadedPixels;
		static inline std::unordered_set<size_t> s_seenGlyphBakeKeys;
		static inline Texture s_whiteTexture;
		// GPU へ送った時点のアトラスの状態。ImGui の動的アトラスは、このSystemを通らない呼び出し
		// （ImGui自身の文字・HUDの文字幅計測・演出の文字幅計測など）でも文字が増え、満杯になると
		// 「使われていない文字を捨てて並べ直す（Repack）」や「大きくする（Grow）」が起きる。
		// その時は全部の文字のUVが動くので、送った時の状態と比べて変わっていたら必ず送り直す。
		static inline uint64_t s_fontAtlasUploadedLayoutStamp = 0; // テクスチャの作り直し（Repack/Grow）
		static inline uint64_t s_fontAtlasUploadedContentStamp = 0; // 文字の追加・破棄も含む

		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);

		static uint32_t DecodeUtf8Codepoint(const std::string& bytes);

		struct FontGlyphLookup
		{
			const ImFontGlyph* glyph = nullptr;
			float scale = 1.0f;
		};

		static float GetDefaultAtlasFontSize();

		static ImFont* GetDefaultFontSafe();

		static float GetStableAtlasFontSize(const cmp_StringRender& text, const std::string& fontPath, float displayFontSize);

		static void NoteGlyphAtlasDependency(ImFont* font, float atlasFontSize, uint32_t codepoint);

		static FontGlyphLookup LookupFontGlyph(ImFont* font, float atlasFontSize, float drawScale, uint32_t codepoint);

		static void PrimeGlyphForAtlas(ImFont* font, float atlasFontSize, uint32_t codepoint);

		static DirectX::XMFLOAT2 ResolveGamePosition(World& world, Entity e, cmp_StringRender& text);

		static DirectX::XMFLOAT2 ResolvePivot(const cmp_StringRender& text);

		static DirectX::XMFLOAT4 ApplyOpacity(DirectX::XMFLOAT4 color, float alpha);

		static DirectX::XMFLOAT4 LerpColor(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t);

		static ImFont* ResolveFontForPath(cmp_StringRender& text, const std::string& fontPath, float fontSize);

		static ImFont* ResolveFont(cmp_StringRender& text, float fontSize);

		static DirectX::XMFLOAT4 ResolveGlyphColorAt(const GlyphDraw& glyph, const ImVec2& totalSize, float sampleX, float sampleY, float timeSeconds);

		static bool EnsureWhiteTexture();

		static uint64_t MixAtlasStamp(uint64_t h, uint64_t v);

		// Repack / Grow のたびに ImGui は新しい ImTextureData を作るので、ポインタ・番号・大きさで分かる。
		static uint64_t ComputeAtlasLayoutStamp(const ImFontAtlas* atlas);

		// 文字が1つ増えても・捨てられても変わる。どこから文字が増えたかに関係なく、送り直しが要るかが分かる。
		static uint64_t ComputeAtlasContentStamp(const ImFontAtlas* atlas);

		static void MarkFontAtlasUploaded(const ImFontAtlas* atlas);

		static bool EnsureFontAtlasTexture(bool allowGpuUpload);

		static DirectX::XMMATRIX ApplySpriteTransformScaleMode(const DirectX::XMMATRIX& matrix, int transformScaleMode);

		static DirectX::XMMATRIX ResolveSpriteWorldMatrix(World& world, Entity e, cmp_SpriteRenderer& sr);

		static NineSliceWorldScale SplitNineSliceWorldScale(const DirectX::XMMATRIX& world);

		static void ClampNineSliceSourceBorders(const Texture& tex, const cmp_SpriteRenderer& sr,
			float& left, float& right, float& top, float& bottom);

		static void ClampNineSliceDestinationBorders(const DirectX::XMFLOAT4& outer, const cmp_SpriteRenderer& sr,
			float sourceLeft, float sourceRight, float sourceTop, float sourceBottom,
			float& dstLeft, float& dstRight, float& dstTop, float& dstBottom);

		static void DrawNineSlice(SpriteShader& sprite, const Texture& tex, const cmp_SpriteRenderer& sr,
			const DirectX::XMFLOAT4& outerRect, const DirectX::XMMATRIX& world);

		static void DrawGaugeBar(SpriteShader& sprite, const cmp_SpriteRenderer& sr,
			const DirectX::XMFLOAT4& outerRect, const DirectX::XMMATRIX& world);

		// cmp_CurvedUi2D が付いていて有効なら曲線を返す。無ければ nullptr。
		// 持たないUIはこの後の分岐に入らず、従来と同じ描画呼び出しのままになる。
		static const cmp_CurvedUi2D* ResolveCurve(World& world, Entity e);

		// 頂点側で曲げるのは旧方式の時だけ。
		// オフスクリーン方式では合成時にまとめて歪めるので、ここでは何もしない。
		// 両方効かせると二重に曲がる。
		static const cmp_CurvedUi2D* ResolveGeometryCurve(World& world, Entity e);

		static HRShader::CurvedUiSurface& GetCurvedUiSurface();

		static HRShader::CurvedUiSurface::WarpParams BuildWarpParams(const cmp_CurvedUi2D& curve);

		// 文字列を弧へ乗せる時の情報。
		// scale は文字列ごとに一度だけ決め、anchor を基準に字の位置ごと拡縮する。
		// こうしないと1文字ずつ別倍率になって字間が割れる。
		struct CurvedTextContext
		{
			const cmp_CurvedUi2D* curve = nullptr;
			float scale = 1.0f;
			float anchorX = 0.0f;
			float anchorY = 0.0f;

			// 文字の矩形を基準点まわりで拡縮する。
			void ApplyToRect(DirectX::XMFLOAT4& rect) const;

			DirectX::XMMATRIX BuildWorld(const DirectX::XMFLOAT4& rect) const;
		};

		// ローカル座標の点をワールド行列で2D空間へ移す。曲線はこのX座標で評価する。
		static DirectX::XMFLOAT2 LocalToGamePoint(const DirectX::XMMATRIX& world, float lx, float ly);

		// 画像を横方向へ切り分け、各スライスのUVを切り出して曲線上へ並べる。
		// スライスごとにワールド行列を差し替えるだけなので、
		// 追加のレンダーターゲットもピクセルシェーダーも要らない。
		// applyDisplacement=false なら太さだけ反映し、曲げは行わない。
		// オフスクリーン方式では曲げをシェーダーが担当するので、そちらを使う。
		// 太さまでシェーダーに任せると縦スケールが文字にも掛かって字が伸びる。
		static void DrawCurvedSprite(
			SpriteShader& sprite,
			const Texture& tex,
			cmp_SpriteRenderer& sr,
			const DirectX::XMFLOAT4& rect,
			const DirectX::XMMATRIX& world,
			const cmp_CurvedUi2D& curve,
			bool applyDisplacement);

		static void DrawOneSprite(World& world, SpriteShader& sprite, DrawItem& item);

		static ImVec2 MeasureGlyph(ImFont* font, float atlasFontSize, float drawScale, const std::string& bytes);

		static bool BuildGlyphLayout(
			cmp_StringRender& text,
			std::vector<GlyphDraw>& glyphs,
			ImVec2& totalSize);

		// ---- 文字の並べ方のキャッシュ ----
		// 以前は毎フレーム、全ての文字列について2回（準備と描画）文字ごとにフォント検索・計測・スタイル複製をしていた。
		// 文字列が多い画面（設定画面など）ではこれだけで 30ms 以上かかっていたので、
		// 文字・フォント・大きさが変わった時だけ並べ直し、色だけ変わった時はスタイルだけ直す。
		struct LayoutCacheEntry
		{
			const World* world = nullptr;
			uint32_t generation = 0;
			uint64_t geometryKey = 0;
			uint64_t styleKey = 0;
			uint64_t lastUsedFrame = 0;
			bool valid = false;
			std::vector<GlyphDraw> glyphs;
			ImVec2 size{ 0.0f, 0.0f };
		};
		static inline std::unordered_map<uint64_t, LayoutCacheEntry> s_layoutCache;
		static inline uint64_t s_layoutFrame = 0;

		static uint64_t HashBytes(uint64_t h, const void* data, size_t size);
		template<class T> static uint64_t HashValue(uint64_t h, const T& v);
		static uint64_t HashString(uint64_t h, const std::string& v);

		static uint64_t GeometryKeyOf(const cmp_StringRender& t);

		static uint64_t StyleKeyOf(const cmp_StringRender& t);

		// 並べ終わった文字を返す。無ければ nullptr。
		static const LayoutCacheEntry* GetGlyphLayout(const World& world, Entity e, cmp_StringRender& text);

		// しばらく使われていない（消えた Entity の）キャッシュを捨てる。
		static void PruneGlyphLayoutCache();

		static void DrawSolidRect(SpriteShader& sprite, const DirectX::XMFLOAT4& rect, const DirectX::XMFLOAT4& color,
			const CurvedTextContext* ctx = nullptr);

		static void DrawGlyphSprite(
			SpriteShader& sprite,
			const GlyphDraw& glyph,
			float originLeft,
			float originTop,
			float addX,
			float addY,
			const DirectX::XMFLOAT4& color,
			float sliceLocalX0 = -FLT_MAX,
			float sliceLocalX1 = FLT_MAX,
			const CurvedTextContext* ctx = nullptr);

		// 1文字を横に切って、ストリップごとに曲線へ乗せる。
		// DrawGlyphSprite が元から持っている切り出し機能をそのまま使うので、
		// 各ストリップは font atlas を直接サンプルする。RTを経由しないため字が滲まない。
		static void DrawCurvedGlyph(
			SpriteShader& sprite,
			const GlyphDraw& glyph,
			float originLeft,
			float originTop,
			float addX,
			float addY,
			const DirectX::XMFLOAT4& color,
			const CurvedTextContext* ctx);

		static void DrawGradientGlyphSlices(
			SpriteShader& sprite,
			const GlyphDraw& glyph,
			const ImVec2& totalSize,
			float originLeft,
			float originTop,
			float timeSeconds,
			float opacity,
			const CurvedTextContext* ctx = nullptr);

		static void DrawOneString(World& world, SpriteShader& sprite, DrawItem& item);

		static void DrawDebugWindow(size_t stringCount, size_t spriteCount);

	public:
		SystemPhaseMask GetPhaseMask() const override;

		static void PrepareStringRenderResources(World& world);

		void Update(World& world, float dt) override;

		void EditorPreview(World& world, float /*dt*/) override;

		void DrawSprite2D(World& world) override;

		void ExportToEditor(World& world) override;
	};
}

namespace ECS { using Render_String2D = sys_RenderString2D; }
