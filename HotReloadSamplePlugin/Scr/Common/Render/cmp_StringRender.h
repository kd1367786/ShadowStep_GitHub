#pragma once

#include <algorithm>
#include <cfloat>
#include <array>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "Pch.h"

#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// 2D文字列描画用コンポーネント。
	// 画面中心を原点にした Sprite2D と同じ座標系で扱う。
	struct cmp_StringRender : public IComponent
	{
		struct Utf8Char
		{
			std::string bytes;
			int byteBegin = 0;
			int byteEnd = 0;
		};

		struct RichStyleSpan
		{
			int begin = 0; // UTF-8文字単位。begin <= index < end
			int end = 0;

			bool overrideFont = false;
			std::string fontPath;

			bool overrideSize = false;
			float fontSize = 32.0f;

			bool overrideColor = false;
			DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };

			bool setUnderline = false;
			bool underline = false;

			bool setBackground = false;
			bool background = false;
			DirectX::XMFLOAT4 backgroundColor{ 0.0f, 0.0f, 0.0f, 0.35f };

			bool setGradient = false;
			bool gradient = false;
			DirectX::XMFLOAT4 gradientLeft{ 1.0f, 1.0f, 1.0f, 1.0f };
			DirectX::XMFLOAT4 gradientRight{ 0.4f, 0.8f, 1.0f, 1.0f };
			float gradientStrength = 1.0f;
			float gradientAngleDeg = 0.0f;
			float gradientRangePx = 0.0f; // 0=選択範囲/文字全体に1回だけ。1以上=そのpx幅で繰り返す。
			float gradientOffset = 0.0f;  // 色位置の手動オフセット。
			bool gradientAnimate = false;
			float gradientAnimSpeed = 0.0f; // 1.0 = 1秒で1周。
			std::vector<DirectX::XMFLOAT4> gradientColors;
		};

		struct ResolvedStyle
		{
			std::string fontPath;
			float fontSize = 32.0f;
			DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
			bool underline = false;
			bool background = false;
			DirectX::XMFLOAT4 backgroundColor{ 0.0f, 0.0f, 0.0f, 0.35f };
			bool gradient = false;
			DirectX::XMFLOAT4 gradientLeft{ 1.0f, 1.0f, 1.0f, 1.0f };
			DirectX::XMFLOAT4 gradientRight{ 0.4f, 0.8f, 1.0f, 1.0f };
			float gradientStrength = 1.0f;
			float gradientAngleDeg = 0.0f;
			float gradientRangePx = 0.0f; // 0=選択範囲/文字全体に1回だけ。1以上=そのpx幅で繰り返す。
			float gradientOffset = 0.0f;  // 色位置の手動オフセット。
			bool gradientAnimate = false;
			float gradientAnimSpeed = 0.0f; // 1.0 = 1秒で1周。
			std::vector<DirectX::XMFLOAT4> gradientColors;
		};

		std::string text = "Text";
		std::string fontPath;
		DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT2 offset{ 0.0f, 0.0f };
		DirectX::XMFLOAT2 pivot{ 0.0f, 0.0f }; // 0,0=左上 / 0.5,0.5=中央 / 1,1=右下

		// ONにすると、TransformComponent のワールド位置を「文字全体の中央」として描画する。
		// offset は Transform の位置に対する最終的な2Dオフセットとして扱い、Transform Scale では拡縮しない。
		bool centerToTransformPosition = false;

		// ONにするとTransformComponentに頼らず、画面中心原点の固定座標で描画する。
		// UIテキスト・初回演出の説明文など、Entity移動に追従させたくない文字向け。
		bool useFixedScreenPosition = false;
		DirectX::XMFLOAT2 fixedScreenPosition{ 0.0f, 0.0f };

		// ノードからの表示演出用。enabledは描画そのもののON/OFF、displayAlphaはフェード用の最終透明度。
		float displayAlpha = 1.0f;
		bool fadeActive = false;
		float fadeFromAlpha = 1.0f;
		float fadeToAlpha = 1.0f;
		float fadeDuration = 0.0f;
		float fadeElapsed = 0.0f;
		bool fadeDisableWhenComplete = false;

		float fontSize = 32.0f;

		// 大きい文字を描く時、表示サイズより少し大きいフォントAtlasを使って粗さを抑える。
		// 既存データはONとして読み込むので、Font Sizeを上げるだけで綺麗になりやすい。
		bool highQualityLargeText = true;
		float fontBakeScale = 1.5f;
		float maxFontBakeSize = 384.0f;

		float wrapWidth = 0.0f;
		bool enabled = true;
		bool clipToGameViewport = true;
		bool shadow = false;
		DirectX::XMFLOAT2 shadowOffset{ 2.0f, 2.0f };
		DirectX::XMFLOAT4 shadowColor{ 0.0f, 0.0f, 0.0f, 0.65f };
		int layer = 0;

		// 文字全体にかかる基本グラデーション。範囲装飾のGradientがある文字はそちらを優先する。
		bool gradient = false;
		DirectX::XMFLOAT4 gradientLeft{ 1.0f, 0.55f, 0.15f, 1.0f };
		DirectX::XMFLOAT4 gradientRight{ 0.15f, 0.75f, 1.0f, 1.0f };
		float gradientStrength = 1.0f;
		float gradientAngleDeg = 0.0f;
		float gradientRangePx = 0.0f;
		float gradientOffset = 0.0f;
		bool gradientAnimate = false;
		float gradientAnimSpeed = 0.0f;
		std::vector<DirectX::XMFLOAT4> gradientColors;

		// Word風の範囲装飾。タグ文字列ではなく、Inspectorの選択範囲に対して保存される。
		bool richTextEnabled = false;
		std::vector<RichStyleSpan> richSpans;

		bool m_editorLastFontLoadFailed = false;
		int m_editorSelectionBegin = 0;
		int m_editorSelectionEnd = 0;
		bool m_editorDraggingSelection = false;
		bool m_editorToolInitialized = false;
		int m_editorToolSyncBegin = -1;
		int m_editorToolSyncEnd = -1;
		float m_editorToolFontSize = 32.0f;
		std::string m_editorToolFontPath;
		DirectX::XMFLOAT4 m_editorToolColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 m_editorToolBackgroundColor{ 0.0f, 0.0f, 0.0f, 0.45f };
		DirectX::XMFLOAT4 m_editorToolGradientLeft{ 1.0f, 0.55f, 0.15f, 1.0f };
		DirectX::XMFLOAT4 m_editorToolGradientRight{ 0.15f, 0.75f, 1.0f, 1.0f };
		float m_editorToolGradientStrength = 1.0f;
		float m_editorToolGradientAngleDeg = 0.0f;
		float m_editorToolGradientRangePx = 0.0f;
		float m_editorToolGradientOffset = 0.0f;
		bool m_editorToolGradientAnimate = false;
		float m_editorToolGradientAnimSpeed = 0.0f;
		std::vector<DirectX::XMFLOAT4> m_editorToolGradientColors;

		static std::string NormalizeSlashes(std::string s)
		{
			return StringUtil::NormalizeSlashesCopy(s);
		}

		static bool IsSupportedFontPath(const std::string& p)
		{
			const std::string s = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(p));
			const size_t dot = s.find_last_of('.');
			if (dot == std::string::npos) return false;
			const std::string ext = s.substr(dot);
			return ext == ".ttf" || ext == ".ttc" || ext == ".otf";
		}

		static bool OpenFontFileDialog(std::string& filepath)
		{
			return Win32FileDialog::OpenSingleFileDialog(
				nullptr,
				filepath,
				std::filesystem::path("Asset") / "Font",
				L"Font (*.ttf;*.ttc;*.otf)\0*.ttf;*.ttc;*.otf\0All Files (*.*)\0*.*\0",
				L"ttf",
				L"フォントファイルを選択");
		}

		static std::vector<Utf8Char> SplitUtf8Text(const std::string& s)
		{
			std::vector<Utf8Char> out;
			out.reserve(s.size());

			for (size_t i = 0; i < s.size();)
			{
				const unsigned char c = static_cast<unsigned char>(s[i]);
				size_t len = 1;
				if ((c & 0x80u) == 0x00u) len = 1;
				else if ((c & 0xE0u) == 0xC0u) len = 2;
				else if ((c & 0xF0u) == 0xE0u) len = 3;
				else if ((c & 0xF8u) == 0xF0u) len = 4;
				if (i + len > s.size()) len = 1;

				Utf8Char ch;
				ch.byteBegin = static_cast<int>(i);
				ch.byteEnd = static_cast<int>(i + len);
				ch.bytes = s.substr(i, len);
				out.push_back(std::move(ch));
				i += len;
			}
			return out;
		}

		int GetCharCount() const
		{
			return static_cast<int>(SplitUtf8Text(text).size());
		}

		static DirectX::XMFLOAT4 ReadColor(const Json& json, const char* key, const DirectX::XMFLOAT4& fallback)
		{
			DirectX::XMFLOAT4 out = fallback;
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 4)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
				out.z = json[key][2].get<float>();
				out.w = json[key][3].get<float>();
			}
			return out;
		}

		static Json WriteColor(const DirectX::XMFLOAT4& c)
		{
			return Json::array({ c.x, c.y, c.z, c.w });
		}


		static std::vector<DirectX::XMFLOAT4> MakeDefaultGradientColors(
			const DirectX::XMFLOAT4& left = DirectX::XMFLOAT4{ 1.0f, 0.55f, 0.15f, 1.0f },
			const DirectX::XMFLOAT4& right = DirectX::XMFLOAT4{ 0.15f, 0.75f, 1.0f, 1.0f })
		{
			std::vector<DirectX::XMFLOAT4> colors;
			colors.push_back(left);
			colors.push_back(right);
			return colors;
		}

		static std::vector<DirectX::XMFLOAT4> MakeRainbowGradientColors()
		{
			return std::vector<DirectX::XMFLOAT4>{
				DirectX::XMFLOAT4{ 1.0f, 0.10f, 0.10f, 1.0f },
				DirectX::XMFLOAT4{ 1.0f, 0.55f, 0.05f, 1.0f },
				DirectX::XMFLOAT4{ 1.0f, 0.95f, 0.05f, 1.0f },
				DirectX::XMFLOAT4{ 0.10f, 0.85f, 0.20f, 1.0f },
				DirectX::XMFLOAT4{ 0.10f, 0.55f, 1.0f, 1.0f },
				DirectX::XMFLOAT4{ 0.25f, 0.20f, 1.0f, 1.0f },
				DirectX::XMFLOAT4{ 0.75f, 0.15f, 1.0f, 1.0f },
			};
		}

		static void NormalizeGradientColors(std::vector<DirectX::XMFLOAT4>& colors, const DirectX::XMFLOAT4& left, const DirectX::XMFLOAT4& right)
		{
			if (colors.empty())
			{
				colors.push_back(left);
				colors.push_back(right);
			}
			else if (colors.size() == 1)
			{
				colors.push_back(colors.front());
			}
			if (colors.size() > 8)
			{
				colors.resize(8);
			}
		}

		static Json WriteGradientColors(const std::vector<DirectX::XMFLOAT4>& colors)
		{
			Json out = Json::array();
			for (const auto& c : colors)
			{
				out.push_back(WriteColor(c));
			}
			return out;
		}

		static std::vector<DirectX::XMFLOAT4> ReadGradientColors(const Json& json, const char* key)
		{
			std::vector<DirectX::XMFLOAT4> colors;
			if (!json.contains(key) || !json[key].is_array()) return colors;
			for (const auto& item : json[key])
			{
				if (!item.is_array() || item.size() < 4) continue;
				DirectX::XMFLOAT4 c{ 1.0f, 1.0f, 1.0f, 1.0f };
				c.x = item[0].get<float>();
				c.y = item[1].get<float>();
				c.z = item[2].get<float>();
				c.w = item[3].get<float>();
				colors.push_back(c);
				if (colors.size() >= 8) break;
			}
			return colors;
		}

		static DirectX::XMFLOAT4 LerpGradientColor(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
		{
			t = std::clamp(t, 0.0f, 1.0f);
			return DirectX::XMFLOAT4(
				a.x + (b.x - a.x) * t,
				a.y + (b.y - a.y) * t,
				a.z + (b.z - a.z) * t,
				a.w + (b.w - a.w) * t);
		}

		static DirectX::XMFLOAT4 SampleGradientStops(
			const std::vector<DirectX::XMFLOAT4>& colors,
			const DirectX::XMFLOAT4& left,
			const DirectX::XMFLOAT4& right,
			float t)
		{
			t = std::clamp(t, 0.0f, 1.0f);
			if (colors.empty())
			{
				return LerpGradientColor(left, right, t);
			}
			if (colors.size() == 1)
			{
				return colors.front();
			}
			const float scaled = t * static_cast<float>(colors.size() - 1);
			const int idx = std::clamp(static_cast<int>(scaled), 0, static_cast<int>(colors.size()) - 2);
			const float localT = scaled - static_cast<float>(idx);
			return LerpGradientColor(colors[static_cast<size_t>(idx)], colors[static_cast<size_t>(idx + 1)], localT);
		}

		static float Wrap01(float v)
		{
			float r = v - std::floor(v);
			if (r < 0.0f) r += 1.0f;
			return r;
		}

		static float ComputeGradientPhase(const ResolvedStyle& style, float timeSeconds)
		{
			float phase = style.gradientOffset;
			if (style.gradientAnimate)
			{
				phase += timeSeconds * style.gradientAnimSpeed;
			}
			return phase;
		}

		static float ComputeGradientT(float sampleX, float sampleY, float totalW, float totalH, float angleDeg, float rangePx, float phase)
		{
			const float pi = 3.14159265358979323846f;
			const float rad = angleDeg * pi / 180.0f;
			const float dx = std::cos(rad);
			const float dy = std::sin(rad);

			if (rangePx >= 1.0f)
			{
				const float projected = sampleX * dx + sampleY * dy;
				return Wrap01(projected / std::max(1.0f, rangePx) + phase);
			}

			const float safeW = std::max(1.0f, totalW);
			const float safeH = std::max(1.0f, totalH);
			const float nx = sampleX / safeW - 0.5f;
			const float ny = sampleY / safeH - 0.5f;
			const float range = std::max(0.0001f, 0.5f * (std::abs(dx) + std::abs(dy)));
			const float projected = nx * dx + ny * dy;
			const float base = std::clamp((projected / range + 1.0f) * 0.5f, 0.0f, 1.0f);
			if (std::abs(phase) < 0.000001f) return base;
			return Wrap01(base + phase);
		}

		static DirectX::XMFLOAT4 EvaluateGradientColor(const ResolvedStyle& style, float t)
		{
			if (!style.gradient)
			{
				return style.color;
			}
			const DirectX::XMFLOAT4 sampled = SampleGradientStops(style.gradientColors, style.gradientLeft, style.gradientRight, t);
			return LerpGradientColor(style.color, sampled, std::clamp(style.gradientStrength, 0.0f, 1.0f));
		}

		static DirectX::XMFLOAT4 EvaluateGradientColorAt(const ResolvedStyle& style, float sampleX, float sampleY, float totalW, float totalH, float timeSeconds)
		{
			if (!style.gradient) return style.color;
			const float t = ComputeGradientT(
				sampleX, sampleY, totalW, totalH, style.gradientAngleDeg,
				style.gradientRangePx, ComputeGradientPhase(style, timeSeconds));
			return EvaluateGradientColor(style, t);
		}

		void SetText(const std::string& s)
		{
			text = s;
			ClampRichSpans();
		}

		void SetText(const char* s)
		{
			text = s ? s : "";
			ClampRichSpans();
		}

		void SetFontPath(const std::string& path)
		{
			fontPath = NormalizeSlashes(path);
			m_editorLastFontLoadFailed = false;
		}

		void SetPositionOffset(float x, float y)
		{
			offset = { x, y };
		}

		void SetFixedScreenPosition(float x, float y)
		{
			useFixedScreenPosition = true;
			fixedScreenPosition = { x, y };
		}

		void UseTransformPosition()
		{
			useFixedScreenPosition = false;
		}

		void SetDisplayAlpha(float alpha)
		{
			displayAlpha = std::clamp(alpha, 0.0f, 1.0f);
			fadeActive = false;
		}

		void BeginFadeTo(float targetAlpha, float durationSeconds, bool disableWhenComplete)
		{
			enabled = true;
			fadeFromAlpha = std::clamp(displayAlpha, 0.0f, 1.0f);
			fadeToAlpha = std::clamp(targetAlpha, 0.0f, 1.0f);
			fadeDuration = std::max(0.0f, durationSeconds);
			fadeElapsed = 0.0f;
			fadeDisableWhenComplete = disableWhenComplete;
			if (fadeDuration <= 0.0001f)
			{
				displayAlpha = fadeToAlpha;
				fadeActive = false;
				if (fadeDisableWhenComplete && displayAlpha <= 0.0001f) enabled = false;
			}
			else
			{
				fadeActive = true;
			}
		}

		void UpdateFade(float dt)
		{
			if (!fadeActive) return;
			if (dt < 0.0f) dt = 0.0f;
			fadeElapsed += dt;
			const float t = fadeDuration <= 0.0001f ? 1.0f : std::clamp(fadeElapsed / fadeDuration, 0.0f, 1.0f);
			displayAlpha = fadeFromAlpha + (fadeToAlpha - fadeFromAlpha) * t;
			displayAlpha = std::clamp(displayAlpha, 0.0f, 1.0f);
			if (t >= 1.0f)
			{
				fadeActive = false;
				if (fadeDisableWhenComplete && displayAlpha <= 0.0001f) enabled = false;
			}
		}

		void SetWholeTextGradient(bool enabledValue, const DirectX::XMFLOAT4& left, const DirectX::XMFLOAT4& right,
			float strength, float angleDeg, float rangePx, float offsetValue, bool animate, float animSpeed,
			std::vector<DirectX::XMFLOAT4> colors = {})
		{
			gradient = enabledValue;
			gradientLeft = left;
			gradientRight = right;
			gradientStrength = std::clamp(strength, 0.0f, 1.0f);
			gradientAngleDeg = angleDeg;
			gradientRangePx = std::max(0.0f, rangePx);
			gradientOffset = std::isfinite(offsetValue) ? offsetValue : 0.0f;
			gradientAnimate = animate;
			gradientAnimSpeed = std::isfinite(animSpeed) ? animSpeed : 0.0f;
			gradientColors = std::move(colors);
			NormalizeGradientColors(gradientColors, gradientLeft, gradientRight);
		}

		void NormalizeSelection(int& begin, int& end) const
		{
			const int count = GetCharCount();
			begin = std::clamp(begin, 0, count);
			end = std::clamp(end, 0, count);
			if (begin > end) std::swap(begin, end);
		}

		void ClampRichSpans()
		{
			const int count = GetCharCount();
			for (auto& span : richSpans)
			{
				span.begin = std::clamp(span.begin, 0, count);
				span.end = std::clamp(span.end, 0, count);
				if (span.begin > span.end) std::swap(span.begin, span.end);
				span.fontPath = NormalizeSlashes(span.fontPath);
				span.fontSize = std::max(1.0f, span.fontSize);
				span.gradientStrength = std::clamp(span.gradientStrength, 0.0f, 1.0f);
				span.gradientRangePx = std::max(0.0f, span.gradientRangePx);
				if (!std::isfinite(span.gradientOffset)) span.gradientOffset = 0.0f;
				if (!std::isfinite(span.gradientAnimSpeed)) span.gradientAnimSpeed = 0.0f;
				NormalizeGradientColors(span.gradientColors, span.gradientLeft, span.gradientRight);
			}
			richSpans.erase(
				std::remove_if(richSpans.begin(), richSpans.end(), [](const RichStyleSpan& s) { return s.begin >= s.end; }),
				richSpans.end());

			m_editorSelectionBegin = std::clamp(m_editorSelectionBegin, 0, count);
			m_editorSelectionEnd = std::clamp(m_editorSelectionEnd, 0, count);
		}

		ResolvedStyle ResolveStyleAt(int charIndex) const
		{
			ResolvedStyle style;
			style.fontPath = fontPath;
			style.fontSize = fontSize;
			style.color = color;
			style.gradient = gradient;
			style.gradientLeft = gradientLeft;
			style.gradientRight = gradientRight;
			style.gradientStrength = std::clamp(gradientStrength, 0.0f, 1.0f);
			style.gradientAngleDeg = gradientAngleDeg;
			style.gradientRangePx = std::max(0.0f, gradientRangePx);
			style.gradientOffset = gradientOffset;
			style.gradientAnimate = gradientAnimate;
			style.gradientAnimSpeed = gradientAnimSpeed;
			style.gradientColors = gradientColors;
			NormalizeGradientColors(style.gradientColors, style.gradientLeft, style.gradientRight);

			if (!richTextEnabled)
			{
				return style;
			}

			for (const auto& span : richSpans)
			{
				if (charIndex < span.begin || charIndex >= span.end) continue;
				if (span.overrideFont) style.fontPath = span.fontPath;
				if (span.overrideSize) style.fontSize = std::max(1.0f, span.fontSize);
				if (span.overrideColor) style.color = span.color;
				if (span.setUnderline) style.underline = span.underline;
				if (span.setBackground)
				{
					style.background = span.background;
					style.backgroundColor = span.backgroundColor;
				}
				if (span.setGradient)
				{
					style.gradient = span.gradient;
					style.gradientLeft = span.gradientLeft;
					style.gradientRight = span.gradientRight;
					style.gradientStrength = std::clamp(span.gradientStrength, 0.0f, 1.0f);
					style.gradientAngleDeg = span.gradientAngleDeg;
					style.gradientRangePx = std::max(0.0f, span.gradientRangePx);
					style.gradientOffset = span.gradientOffset;
					style.gradientAnimate = span.gradientAnimate;
					style.gradientAnimSpeed = span.gradientAnimSpeed;
					style.gradientColors = span.gradientColors;
					NormalizeGradientColors(style.gradientColors, style.gradientLeft, style.gradientRight);
				}
			}
			return style;
		}

		bool HasActiveRichText() const
		{
			return richTextEnabled && std::any_of(richSpans.begin(), richSpans.end(), [](const RichStyleSpan& span)
				{
					return span.begin < span.end &&
						(span.overrideFont || span.overrideSize || span.overrideColor ||
						 span.setUnderline || span.setBackground || span.setGradient);
				});
		}

		static bool HasAnyRichProperty(const RichStyleSpan& span)
		{
			return span.overrideFont || span.overrideSize || span.overrideColor ||
				span.setUnderline || span.setBackground || span.setGradient;
		}

		static void StripPatchProperties(RichStyleSpan& dst, const RichStyleSpan& patch)
		{
			if (patch.overrideFont)
			{
				dst.overrideFont = false;
				dst.fontPath.clear();
			}
			if (patch.overrideSize)
			{
				dst.overrideSize = false;
			}
			if (patch.overrideColor)
			{
				dst.overrideColor = false;
			}
			if (patch.setUnderline)
			{
				dst.setUnderline = false;
			}
			if (patch.setBackground)
			{
				dst.setBackground = false;
			}
			if (patch.setGradient)
			{
				dst.setGradient = false;
			}
		}

		void ApplyRichSpanToSelection(RichStyleSpan patch)
		{
			int begin = m_editorSelectionBegin;
			int end = m_editorSelectionEnd;
			NormalizeSelection(begin, end);
			if (begin == end || !HasAnyRichProperty(patch)) return;

			patch.begin = begin;
			patch.end = end;
			patch.fontPath = NormalizeSlashes(patch.fontPath);
			patch.fontSize = std::max(1.0f, patch.fontSize);
			patch.gradientStrength = std::clamp(patch.gradientStrength, 0.0f, 1.0f);
			patch.gradientRangePx = std::max(0.0f, patch.gradientRangePx);
			if (!std::isfinite(patch.gradientOffset)) patch.gradientOffset = 0.0f;
			if (!std::isfinite(patch.gradientAnimSpeed)) patch.gradientAnimSpeed = 0.0f;
			NormalizeGradientColors(patch.gradientColors, patch.gradientLeft, patch.gradientRight);

			std::vector<RichStyleSpan> next;
			next.reserve(richSpans.size() + 1);

			for (const auto& span : richSpans)
			{
				if (span.end <= begin || span.begin >= end)
				{
					next.push_back(span);
					continue;
				}

				if (span.begin < begin)
				{
					RichStyleSpan left = span;
					left.end = begin;
					if (left.begin < left.end && HasAnyRichProperty(left)) next.push_back(left);
				}

				RichStyleSpan middle = span;
				middle.begin = std::max(span.begin, begin);
				middle.end = std::min(span.end, end);
				StripPatchProperties(middle, patch);
				if (middle.begin < middle.end && HasAnyRichProperty(middle)) next.push_back(middle);

				if (span.end > end)
				{
					RichStyleSpan right = span;
					right.begin = end;
					if (right.begin < right.end && HasAnyRichProperty(right)) next.push_back(right);
				}
			}

			next.push_back(std::move(patch));
			richSpans = std::move(next);
			richTextEnabled = true;
			ClampRichSpans();
		}

		void AddRichSpanForSelection(RichStyleSpan span)
		{
			ApplyRichSpanToSelection(std::move(span));
		}

		void ClearRichSpansInSelection()
		{
			int begin = m_editorSelectionBegin;
			int end = m_editorSelectionEnd;
			NormalizeSelection(begin, end);
			if (begin == end) return;

			std::vector<RichStyleSpan> next;
			next.reserve(richSpans.size());
			for (const auto& span : richSpans)
			{
				if (span.end <= begin || span.begin >= end)
				{
					next.push_back(span);
					continue;
				}

				if (span.begin < begin)
				{
					RichStyleSpan left = span;
					left.end = begin;
					if (left.begin < left.end && HasAnyRichProperty(left)) next.push_back(left);
				}
				if (span.end > end)
				{
					RichStyleSpan right = span;
					right.begin = end;
					if (right.begin < right.end && HasAnyRichProperty(right)) next.push_back(right);
				}
			}
			richSpans = std::move(next);
			if (richSpans.empty()) richTextEnabled = false;
			ClampRichSpans();
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

				void DrawBaseStringEditor();

				static std::string CompactPathForEditor(const std::string& path);

				void DrawFontSelector(const char* label, std::string& targetPath, bool allowDefault);

				static std::string MakeEditorCharLabel(const Utf8Char& ch, int index);

				bool IsEditorIndexSelected(int index) const;

				void SyncEditorToolFromSelectionIfNeeded(int begin, int end);

				void ApplyToolSizeToSelection();

				void ApplyToolColorToSelection();

				void ApplyToolFontToSelection();

				void ApplyToolBackgroundToSelection(bool enabledValue);

				void ApplyToolGradientToSelection(bool enabledValue);

				void DrawRichStylePopup(int charCount);
				void EditorRichStyle_TextLook();
				void EditorRichStyle_Gradient();

		struct EditorGlyphBox
		{
			int index = 0;
			ImVec2 min{ 0.0f, 0.0f };
			ImVec2 max{ 0.0f, 0.0f };
			ImVec2 textPos{ 0.0f, 0.0f };
			float lineY = 0.0f;
			float lineHeight = 0.0f;
			ImFont* font = nullptr;
			float fontSize = 16.0f;
		};

		static ImVec4 ToEditorImVec4(const DirectX::XMFLOAT4& c);


		static ImU32 ToEditorImU32(const DirectX::XMFLOAT4& c);


		static DirectX::XMFLOAT4 LerpEditorColor(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
		{
			t = std::clamp(t, 0.0f, 1.0f);
			return DirectX::XMFLOAT4(
				a.x + (b.x - a.x) * t,
				a.y + (b.y - a.y) * t,
				a.z + (b.z - a.z) * t,
				a.w + (b.w - a.w) * t);
		}

				ImFont* ResolveEditorPreviewFont(const ResolvedStyle& style, float displaySize);

				int HitTestRichEditorIndex(const std::vector<EditorGlyphBox>& boxes, const ImVec2& mouse, int charCount) const;

				void DrawRichTextRangeSelector(const std::vector<Utf8Char>& chars);
				void LayoutRichEditorGlyphs(const std::vector<Utf8Char>& chars, float maxLineWidth, float padding,
					std::vector<EditorGlyphBox>& boxes, std::vector<ResolvedStyle>& styles, float& outMaxUsedX, float& outBottom);
				void HandleRichEditorSelectionInput(const std::vector<EditorGlyphBox>& boxes, const ImVec2& localMouse, bool hovered, int charCount);

				void DrawRichTextEditor();

				void DrawWholeTextGradientEditor();

		void ExposeToEditor() override;
	};
}
