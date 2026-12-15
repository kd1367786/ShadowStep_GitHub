#pragma once

#include <memory>
#include <string>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <system_error>
#include <cstdint>

#include "Pch.h"

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// 2Dスプライト描画用コンポーネント
	struct cmp_SpriteRenderer : public IComponent
	{
		// 生成直後にテクスチャや色を指定しやすくするためのコンストラクタ。
		cmp_SpriteRenderer() = default;
		cmp_SpriteRenderer(std::shared_ptr<Texture> tex,
			DirectX::XMFLOAT4 c = { 1,1,1,1 },
			const DirectX::XMMATRIX& w = DirectX::XMMatrixIdentity(),
			int layer_ = 0)
			: texture(std::move(tex)), color(c), world(w), layer(layer_) {
		}

		std::shared_ptr<Texture> texture{};
		DirectX::XMFLOAT4 color{ 1, 1, 1, 1 };

		std::string texturePath;
		bool m_editorLastTextureLoadFailed = false;

		// Draw Mode = GaugeBar の時に使う塗り画像。
		// texture は枠画像、gaugeFillTexture は中身画像として使う。
		std::shared_ptr<Texture> gaugeFillTexture{};
		std::string gaugeFillTexturePath;
		bool m_editorLastGaugeFillTextureLoadFailed = false;

		enum class AspectMode : int
		{
			Stretch = 0,          // 枠のW/Hへそのまま伸縮する。横だけ伸ばす用途はこれ。
			Fit = 1,              // 枠内に収める。縦横比は保持する
			Fill = 2,             // 枠を覆う。縦横比は保持する
			WidthKeepAspect = 3,  // Widthを基準にHeightを自動計算する
			HeightKeepAspect = 4, // Heightを基準にWidthを自動計算する
		};

		enum class TransformScaleMode : int
		{
			Free = 0,       // Transform Scale X/Yをそのまま使う。横だけ伸ばせる
			UniformMax = 1, // X/Yの大きい方にそろえる
			UniformMin = 2, // X/Yの小さい方にそろえる
			FollowX = 3,    // X倍率をYにも使う
			FollowY = 4,    // Y倍率をXにも使う
		};

		enum class DrawMode : int
		{
			Normal = 0,    // 通常の1枚描画
			NineSlice = 1, // ボタン/パネル用。角と縁の太さを固定して中央だけ伸ばす
			GaugeBar = 2,  // 枠画像 + Fill画像のゲージバー。HP/音量/明るさなど
		};

		bool hasRect = false;
		DirectX::XMFLOAT4 rect{ 0, 0, 0, 0 };

		// RectのW/Hをどう解釈するか。
		// Stretchなら横だけ伸ばせる。Fit/Fill/Width/Heightなら画像比率を保持する。
		int aspectMode = static_cast<int>(AspectMode::Stretch);

		// Transform Scale X/Yの扱い。
		// FreeならTransformで横だけ伸ばせる。Uniform系ならTransform側でも画像比率を保持する。
		int transformScaleMode = static_cast<int>(TransformScaleMode::Free);

		// 旧データ互換用。新規設定は transformScaleMode を使う。
		bool preserveTransformScaleAspect = false;

		// ボタン枠やウィンドウ枠は NineSlice を使うと、サイズを変えても角/縁の太さが変わらない。
		int drawMode = static_cast<int>(DrawMode::Normal);

		// x=Left, y=Right, z=Top, w=Bottom。単位はテクスチャ上のピクセル。
		DirectX::XMFLOAT4 nineSliceBorder{ 16.0f, 16.0f, 16.0f, 16.0f };

		// 画面上での縁の太さ倍率。1.0ならテクスチャのピクセル数と同じ太さ。
		float nineSliceBorderScale = 1.0f;

		// true の時、描画時の角/縁の太さを Source Border と別に指定する。
		// false の時は nineSliceBorder * nineSliceBorderScale を使う。
		bool useCustomNineSliceDrawBorder = false;

		// 描画時の角/縁の太さ。x=Left, y=Right, z=Top, w=Bottom。
		// Source Border とは別物で、見た目の四隅サイズを個別調整したい時に使う。
		DirectX::XMFLOAT4 nineSliceDrawBorder{ 16.0f, 16.0f, 16.0f, 16.0f };

		// GaugeBar用。valueはmin/maxの範囲で正規化され、Fill画像の横幅とUVを切り取る。
		DirectX::XMFLOAT4 gaugeFillColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		float gaugeMinValue = 0.0f;
		float gaugeMaxValue = 1.0f;
		float gaugeValue = 1.0f;
		float gaugeLeftPadding = 0.0f;
		float gaugeRightPadding = 0.0f;
		float gaugeTopPadding = 0.0f;
		float gaugeBottomPadding = 0.0f;
		bool gaugeFillFromLeft = true;

		// 2D描画用のワールド行列。
		DirectX::XMMATRIX world = DirectX::XMMatrixIdentity();

		bool enabled = true;
		int layer = 0;

		// rect は「ローカル中心オフセットX/Y + 表示サイズW/H」として統一する。
		// 画面クリック選択、数値編集、ノード/プログラム制御、後続のアニメーションは
		// すべてこの値を基準にする。
		void SetRect(float centerOffsetX, float centerOffsetY, float width, float height)
		{
			hasRect = true;
			rect = { centerOffsetX, centerOffsetY, std::max(0.0f, width), std::max(0.0f, height) };
		}

		void SetRectSize(float width, float height)
		{
			if (!hasRect)
			{
				SetRect(0.0f, 0.0f, width, height);
				return;
			}
			rect.z = std::max(0.0f, width);
			rect.w = std::max(0.0f, height);
		}

		void ClearRect()
		{
			hasRect = false;
			rect = { 0.0f, 0.0f, 0.0f, 0.0f };
		}

		bool GetEffectiveRect(DirectX::XMFLOAT4& out) const
		{
			out = hasRect ? rect : DirectX::XMFLOAT4{ 0.0f, 0.0f, 100.0f, 100.0f };

			uint32_t texW = 0;
			uint32_t texH = 0;
			if (texture)
			{
				texture->GetSize(texW, texH);
			}

			if (!hasRect)
			{
				if (texW > 0) out.z = static_cast<float>(texW);
				if (texH > 0) out.w = static_cast<float>(texH);
			}
			else
			{
				if (out.z <= 0.0f && texW > 0) out.z = static_cast<float>(texW);
				if (out.w <= 0.0f && texH > 0) out.w = static_cast<float>(texH);
			}

			if (texW > 0 && texH > 0 && out.z > 0.0f && out.w > 0.0f)
			{
				const AspectMode mode = static_cast<AspectMode>(std::clamp(aspectMode, 0, 4));
				const float texAspect = static_cast<float>(texW) / static_cast<float>(texH);
				if (mode == AspectMode::Fit || mode == AspectMode::Fill)
				{
					const float sx = out.z / static_cast<float>(texW);
					const float sy = out.w / static_cast<float>(texH);
					const float s = (mode == AspectMode::Fill) ? std::max(sx, sy) : std::min(sx, sy);
					if (s > 0.0f && std::isfinite(s))
					{
						out.z = static_cast<float>(texW) * s;
						out.w = static_cast<float>(texH) * s;
					}
				}
				else if (mode == AspectMode::WidthKeepAspect)
				{
					out.w = out.z / texAspect;
				}
				else if (mode == AspectMode::HeightKeepAspect)
				{
					out.z = out.w * texAspect;
				}
			}

			return out.z > 0.0f && out.w > 0.0f;
		}

		bool HitTestLocalPoint(float localX, float localY) const
		{
			DirectX::XMFLOAT4 r{};
			if (!GetEffectiveRect(r)) return false;
			const float halfW = r.z * 0.5f;
			const float halfH = r.w * 0.5f;
			return localX >= r.x - halfW && localX <= r.x + halfW &&
				localY >= r.y - halfH && localY <= r.y + halfH;
		}

		static std::string NormalizeSlashes(std::string s)
		{
			return StringUtil::NormalizeSlashesCopy(s);
		}

		static bool IsSupportedTexturePath(const std::string& p)
		{
			std::string s = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(p));
			const size_t dot = s.find_last_of('.');
			if (dot == std::string::npos) return false;
			const std::string ext = s.substr(dot);
			return (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
				ext == ".bmp" || ext == ".tga" || ext == ".dds" ||
				ext == ".tif" || ext == ".tiff");
		}

		static bool OpenTextureFileDialog(std::string& filepath)
		{
			return Win32FileDialog::OpenTextureFileDialog(nullptr, filepath);
		}

		bool LoadTextureFromPath(const std::string& inPath)
		{
			try
			{
				const std::string normalized = NormalizeSlashes(inPath);
				if (!IsSupportedTexturePath(normalized))
				{
					m_editorLastTextureLoadFailed = true;
					return false;
				}

				auto tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(normalized));
				if (!tex)
				{
					m_editorLastTextureLoadFailed = true;
					return false;
				}

				texture = tex;
				texturePath = normalized;
				m_editorLastTextureLoadFailed = false;
				return true;
			}
			catch (...)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}
		}

		bool LoadGaugeFillTextureFromPath(const std::string& inPath)
		{
			try
			{
				const std::string normalized = NormalizeSlashes(inPath);
				if (!IsSupportedTexturePath(normalized))
				{
					m_editorLastGaugeFillTextureLoadFailed = true;
					return false;
				}

				auto tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(normalized));
				if (!tex)
				{
					m_editorLastGaugeFillTextureLoadFailed = true;
					return false;
				}

				gaugeFillTexture = tex;
				gaugeFillTexturePath = normalized;
				m_editorLastGaugeFillTextureLoadFailed = false;
				return true;
			}
			catch (...)
			{
				m_editorLastGaugeFillTextureLoadFailed = true;
				return false;
			}
		}

		float GetNormalizedGaugeValue() const
		{
			const float lo = std::min(gaugeMinValue, gaugeMaxValue);
			const float hi = std::max(gaugeMinValue, gaugeMaxValue);
			const float range = hi - lo;
			if (range <= 0.000001f || !std::isfinite(range)) return 0.0f;
			return std::clamp((gaugeValue - lo) / range, 0.0f, 1.0f);
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		// ExposeToEditor の区画。
		void EditorSprite_Modes();
		void EditorSprite_Gauge();
		void EditorSprite_NineSlice();
		void EditorSprite_Rect();
	};

}
// 後方互換用の型エイリアス。新しいコードでは cmp_SpriteRenderer を使う。
namespace ECS { using SpriteRendererComponent = cmp_SpriteRenderer; }
