#include "Pch.h"
#include "Scr/Common/Render/cmp_StringRender.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

ImVec4 ECS::cmp_StringRender::ToEditorImVec4(const DirectX::XMFLOAT4& c)
{
	return ImVec4(c.x, c.y, c.z, c.w);
}

ImU32 ECS::cmp_StringRender::ToEditorImU32(const DirectX::XMFLOAT4& c)
{
	return ImGui::ColorConvertFloat4ToU32(ToEditorImVec4(c));
}


namespace HRGen_cmp_StringRender
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_StringRender);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr const char* kLegacyTypeKey = "StringRenderComponent";
	static constexpr int kOrder = 315;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_StringRender>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_StringRender>(e))
		{
			w.Emplace<ECS::cmp_StringRender>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_StringRender>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_StringRender>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_StringRender>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static bool SaveAlias(ECS::World&, ECS::Entity, Json&)
	{
		return false;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_StringRender>(e);
		if (!c) c = w.Emplace<ECS::cmp_StringRender>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_StringRender(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_StringRender,
		HRGen_cmp_StringRender::kCategory,
		HRGen_cmp_StringRender::kOrder,
		&HRGen_cmp_StringRender::Has,
		&HRGen_cmp_StringRender::Add,
		&HRGen_cmp_StringRender::Remove,
		&HRGen_cmp_StringRender::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_StringRender::kTypeKey,
		HRGen_cmp_StringRender::kOrder,
		ownerId,
		&HRGen_cmp_StringRender::Has,
		&HRGen_cmp_StringRender::Add,
		&HRGen_cmp_StringRender::SaveMain,
		&HRGen_cmp_StringRender::Load);

	factory.RegisterRawOwned(
		HRGen_cmp_StringRender::kLegacyTypeKey,
		HRGen_cmp_StringRender::kOrder + 10000,
		ownerId,
		&HRGen_cmp_StringRender::Has,
		&HRGen_cmp_StringRender::Add,
		&HRGen_cmp_StringRender::SaveAlias,
		&HRGen_cmp_StringRender::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_StringRender::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_StringRender::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}


namespace ECS
{
	void cmp_StringRender::SaveData(Json& json) const
	{
				json["enabled"] = enabled;
				json["layer"] = layer;
				json["text"] = text;
				json["fontPath"] = fontPath;
				json["fontSize"] = fontSize;
				json["highQualityLargeText"] = highQualityLargeText;
				json["fontBakeScale"] = fontBakeScale;
				json["maxFontBakeSize"] = maxFontBakeSize;
				json["wrapWidth"] = wrapWidth;
				json["clipToGameViewport"] = clipToGameViewport;
				json["shadow"] = shadow;
				json["color"] = WriteColor(color);
				json["offset"] = Json::array({ offset.x, offset.y });
				json["pivot"] = Json::array({ pivot.x, pivot.y });
				json["centerToTransformPosition"] = centerToTransformPosition;
				json["useFixedScreenPosition"] = useFixedScreenPosition;
				json["fixedScreenPosition"] = Json::array({ fixedScreenPosition.x, fixedScreenPosition.y });
				json["displayAlpha"] = displayAlpha;
				json["shadowOffset"] = Json::array({ shadowOffset.x, shadowOffset.y });
				json["shadowColor"] = WriteColor(shadowColor);

				json["gradient"] = gradient;
				json["gradientLeft"] = WriteColor(gradientLeft);
				json["gradientRight"] = WriteColor(gradientRight);
				json["gradientStrength"] = gradientStrength;
				json["gradientAngleDeg"] = gradientAngleDeg;
				json["gradientRangePx"] = gradientRangePx;
				json["gradientOffset"] = gradientOffset;
				json["gradientAnimate"] = gradientAnimate;
				json["gradientAnimSpeed"] = gradientAnimSpeed;
				json["gradientColors"] = WriteGradientColors(gradientColors);

				json["richTextEnabled"] = richTextEnabled;
				json["richSpans"] = Json::array();
				for (const auto& span : richSpans)
				{
					Json s;
					s["begin"] = span.begin;
					s["end"] = span.end;
					s["overrideFont"] = span.overrideFont;
					s["fontPath"] = span.fontPath;
					s["overrideSize"] = span.overrideSize;
					s["fontSize"] = span.fontSize;
					s["overrideColor"] = span.overrideColor;
					s["color"] = WriteColor(span.color);
					s["setUnderline"] = span.setUnderline;
					s["underline"] = span.underline;
					s["setBackground"] = span.setBackground;
					s["background"] = span.background;
					s["backgroundColor"] = WriteColor(span.backgroundColor);
					s["setGradient"] = span.setGradient;
					s["gradient"] = span.gradient;
					s["gradientLeft"] = WriteColor(span.gradientLeft);
					s["gradientRight"] = WriteColor(span.gradientRight);
					s["gradientStrength"] = span.gradientStrength;
					s["gradientAngleDeg"] = span.gradientAngleDeg;
					s["gradientRangePx"] = span.gradientRangePx;
					s["gradientOffset"] = span.gradientOffset;
					s["gradientAnimate"] = span.gradientAnimate;
					s["gradientAnimSpeed"] = span.gradientAnimSpeed;
					s["gradientColors"] = WriteGradientColors(span.gradientColors);
					json["richSpans"].push_back(std::move(s));
				}
			}
}


namespace ECS
{
	void cmp_StringRender::LoadData(const Json& json)
	{
				enabled = json.value("enabled", enabled);
				layer = json.value("layer", layer);
				text = json.value("text", text);
				fontPath = NormalizeSlashes(json.value("fontPath", fontPath));
				fontSize = std::max(1.0f, json.value("fontSize", fontSize));
				highQualityLargeText = json.value("highQualityLargeText", highQualityLargeText);
				fontBakeScale = std::clamp(json.value("fontBakeScale", fontBakeScale), 1.0f, 3.0f);
				maxFontBakeSize = std::clamp(json.value("maxFontBakeSize", maxFontBakeSize), 128.0f, 512.0f);
				wrapWidth = std::max(0.0f, json.value("wrapWidth", wrapWidth));
				clipToGameViewport = json.value("clipToGameViewport", clipToGameViewport);
				shadow = json.value("shadow", shadow);
				m_editorLastFontLoadFailed = false;

				color = ReadColor(json, "color", color);
				if (json.contains("offset") && json["offset"].is_array() && json["offset"].size() >= 2)
				{
					offset.x = json["offset"][0].get<float>();
					offset.y = json["offset"][1].get<float>();
				}
				if (json.contains("pivot") && json["pivot"].is_array() && json["pivot"].size() >= 2)
				{
					pivot.x = std::clamp(json["pivot"][0].get<float>(), 0.0f, 1.0f);
					pivot.y = std::clamp(json["pivot"][1].get<float>(), 0.0f, 1.0f);
				}
				centerToTransformPosition = json.value("centerToTransformPosition", centerToTransformPosition);
				useFixedScreenPosition = json.value("useFixedScreenPosition", useFixedScreenPosition);
				if (json.contains("fixedScreenPosition") && json["fixedScreenPosition"].is_array() && json["fixedScreenPosition"].size() >= 2)
				{
					fixedScreenPosition.x = json["fixedScreenPosition"][0].get<float>();
					fixedScreenPosition.y = json["fixedScreenPosition"][1].get<float>();
				}
				displayAlpha = std::clamp(json.value("displayAlpha", displayAlpha), 0.0f, 1.0f);
				fadeActive = false;
				if (json.contains("shadowOffset") && json["shadowOffset"].is_array() && json["shadowOffset"].size() >= 2)
				{
					shadowOffset.x = json["shadowOffset"][0].get<float>();
					shadowOffset.y = json["shadowOffset"][1].get<float>();
				}
				shadowColor = ReadColor(json, "shadowColor", shadowColor);

				gradient = json.value("gradient", gradient);
				gradientLeft = ReadColor(json, "gradientLeft", gradientLeft);
				gradientRight = ReadColor(json, "gradientRight", gradientRight);
				gradientStrength = std::clamp(json.value("gradientStrength", gradientStrength), 0.0f, 1.0f);
				gradientAngleDeg = json.value("gradientAngleDeg", gradientAngleDeg);
				gradientRangePx = std::max(0.0f, json.value("gradientRangePx", gradientRangePx));
				gradientOffset = json.value("gradientOffset", gradientOffset);
				gradientAnimate = json.value("gradientAnimate", gradientAnimate);
				gradientAnimSpeed = json.value("gradientAnimSpeed", gradientAnimSpeed);
				gradientColors = ReadGradientColors(json, "gradientColors");
				NormalizeGradientColors(gradientColors, gradientLeft, gradientRight);

				const bool hasRichTextEnabledKey = json.contains("richTextEnabled");
				richTextEnabled = json.value("richTextEnabled", richTextEnabled);
				richSpans.clear();
				if (json.contains("richSpans") && json["richSpans"].is_array())
				{
					for (const auto& in : json["richSpans"])
					{
						RichStyleSpan span;
						span.begin = in.value("begin", 0);
						span.end = in.value("end", 0);
						span.overrideFont = in.value("overrideFont", false);
						span.fontPath = NormalizeSlashes(in.value("fontPath", std::string{}));
						span.overrideSize = in.value("overrideSize", false);
						span.fontSize = std::max(1.0f, in.value("fontSize", fontSize));
						span.overrideColor = in.value("overrideColor", false);
						span.color = ReadColor(in, "color", color);
						span.setUnderline = in.value("setUnderline", false);
						span.underline = in.value("underline", false);
						span.setBackground = in.value("setBackground", false);
						span.background = in.value("background", false);
						span.backgroundColor = ReadColor(in, "backgroundColor", span.backgroundColor);
						span.setGradient = in.value("setGradient", false);
						span.gradient = in.value("gradient", false);
						span.gradientLeft = ReadColor(in, "gradientLeft", span.gradientLeft);
						span.gradientRight = ReadColor(in, "gradientRight", span.gradientRight);
						span.gradientStrength = std::clamp(in.value("gradientStrength", span.gradientStrength), 0.0f, 1.0f);
						span.gradientAngleDeg = in.value("gradientAngleDeg", span.gradientAngleDeg);
						span.gradientRangePx = std::max(0.0f, in.value("gradientRangePx", span.gradientRangePx));
						span.gradientOffset = in.value("gradientOffset", span.gradientOffset);
						span.gradientAnimate = in.value("gradientAnimate", span.gradientAnimate);
						span.gradientAnimSpeed = in.value("gradientAnimSpeed", span.gradientAnimSpeed);
						span.gradientColors = ReadGradientColors(in, "gradientColors");
						NormalizeGradientColors(span.gradientColors, span.gradientLeft, span.gradientRight);
						richSpans.push_back(std::move(span));
					}
				}
				ClampRichSpans();
				if (!hasRichTextEnabledKey && !richSpans.empty())
				{
					richTextEnabled = true;
				}
			}
}


namespace ECS
{
	void cmp_StringRender::ExposeToEditor()
	{
				ImGui::Checkbox("有効###Enabled", &enabled);
				ImGui::DragInt("レイヤー###Layer", &layer, 1.0f);
				ImGui::TextDisabled("SpriteRenderer と StringRender は同じ Layer で前後関係を決めます。小さい Layer ほど奥、大きい Layer ほど手前です。");

				DrawBaseStringEditor();

				ImGui::Separator();
				DrawFontSelector("Font", fontPath, true);

				if (!fontPath.empty() && !IsSupportedFontPath(fontPath))
				{
					ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Unsupported font extension. Use .ttf / .ttc / .otf.");
				}
				if (m_editorLastFontLoadFailed)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Font load failed. Check path, extension, or font file.");
				}

				float size = fontSize;
				if (ImGui::DragFloat("フォントサイズ###Font Size", &size, 0.25f, 1.0f, 512.0f))
				{
					fontSize = std::max(1.0f, size);
				}

				ImGui::Checkbox("高品質な大型テキスト###High Quality Large Text", &highQualityLargeText);
				if (highQualityLargeText)
				{
					ImGui::DragFloat("フォントベイク拡大率###Font Bake Scale", &fontBakeScale, 0.05f, 1.0f, 3.0f, "%.2f");
					fontBakeScale = std::clamp(fontBakeScale, 1.0f, 3.0f);
					ImGui::DragFloat("最大フォントベイクサイズ###Max Font Bake Size", &maxFontBakeSize, 8.0f, 128.0f, 512.0f, "%.0f");
					maxFontBakeSize = std::clamp(maxFontBakeSize, 128.0f, 512.0f);
					const float requestedBake = std::clamp(fontSize * fontBakeScale, 1.0f, maxFontBakeSize);
					ImGui::TextDisabled("大きな文字は最終的な拡大縮小の前に%.0fpxでベイクします。", RuntimeFontManager::GetRuntimeBakeSize(requestedBake));
				}
				else
				{
					ImGui::TextDisabled("OFFでは従来の128px固定ベイクを使用します。高速ですが拡大した文字は粗く見える場合があります。");
				}

				ImGui::DragFloat("ラップ幅###Wrap Width", &wrapWidth, 1.0f, 0.0f, 4096.0f);

				float c[4]{ color.x, color.y, color.z, color.w };
				if (ImGui::ColorEdit4("色###Color", c))
				{
					color = { c[0], c[1], c[2], c[3] };
				}

				DrawWholeTextGradientEditor();
				DrawRichTextEditor();

				ImGui::Separator();
				ImGui::TextUnformatted("テキスト位置");
				ImGui::Checkbox("画面固定位置を使用###Use Fixed Screen Position", &useFixedScreenPosition);
				if (useFixedScreenPosition)
				{
					ImGui::TextDisabled("TransformComponentを使わず、画面中心原点の固定座標で描画します。初回説明UIや固定字幕向けです。");
					float fixed[2]{ fixedScreenPosition.x, fixedScreenPosition.y };
					if (ImGui::DragFloat2("固定位置 X/Y###Fixed Position X/Y", fixed, 0.5f))
					{
						fixedScreenPosition = { fixed[0], fixed[1] };
					}
				}
				else
				{
					ImGui::Checkbox("中央テキスト ON 変換位置###Center Text On Transform Position", &centerToTransformPosition);
					if (centerToTransformPosition)
					{
						ImGui::TextDisabled("Transformの位置をテキスト全体の中心にします。オフセットはTransform適用後に加算するため、Scaleを変更してもオフセット量は変わりません。");
					}
				}

				float pos[2]{ offset.x, offset.y };
				if (ImGui::DragFloat2(useFixedScreenPosition ? "Fixed Offset X/Y" : (centerToTransformPosition ? "Center Offset X/Y" : "Offset X/Y"), pos, 0.5f))
				{
					offset = { pos[0], pos[1] };
				}
				ImGui::SameLine();
				if (ImGui::Button("Offsetをリセット###Reset Offset"))
				{
					offset = { 0.0f, 0.0f };
				}

				if (!useFixedScreenPosition && ImGui::Button("設定中央へ変換###Set Center To Transform"))
				{
					centerToTransformPosition = true;
					offset = { 0.0f, 0.0f };
					pivot = { 0.5f, 0.5f };
				}

				float pv[2]{ pivot.x, pivot.y };
				if (ImGui::DragFloat2("基準点###Pivot", pv, 0.01f, 0.0f, 1.0f))
				{
					pivot = { std::clamp(pv[0], 0.0f, 1.0f), std::clamp(pv[1], 0.0f, 1.0f) };
				}
				ImGui::SameLine();
				if (ImGui::Button("中央 Pivot###Center Pivot"))
				{
					pivot = { 0.5f, 0.5f };
				}
				if (!useFixedScreenPosition && centerToTransformPosition)
				{
					ImGui::TextDisabled("Center Text On Transform Positionが有効な間、実効Pivotは中央に固定されます。");
				}

				ImGui::DragFloat("表示透明度###Display Alpha", &displayAlpha, 0.01f, 0.0f, 1.0f, "%.2f");
				displayAlpha = std::clamp(displayAlpha, 0.0f, 1.0f);
				if (fadeActive)
				{
					ImGui::TextDisabled("フェード: %.2f / %.2f", fadeElapsed, fadeDuration);
				}

				ImGui::Checkbox("Clip へゲーム Viewport###Clip To Game Viewport", &clipToGameViewport);

				ImGui::Separator();
				ImGui::Checkbox("影###Shadow", &shadow);
				if (shadow)
				{
					float so[2]{ shadowOffset.x, shadowOffset.y };
					if (ImGui::DragFloat2("影オフセット###Shadow Offset", so, 0.5f))
					{
						shadowOffset = { so[0], so[1] };
					}
					float sc[4]{ shadowColor.x, shadowColor.y, shadowColor.z, shadowColor.w };
					if (ImGui::ColorEdit4("影色###Shadow Color", sc))
					{
						shadowColor = { sc[0], sc[1], sc[2], sc[3] };
					}
				}

				ImGui::TextDisabled(useFixedScreenPosition
					? "Position uses Fixed Screen Position + Offset. Coordinate origin is screen center, same as Sprite2D."
					: "Position uses TransformComponent + Offset. Coordinate origin is screen center, same as Sprite2D.");
			}
}


namespace ECS
{
	void cmp_StringRender::DrawBaseStringEditor()
	{
				ImGui::Separator();
				ImGui::TextUnformatted("文字列");

				std::vector<char> buffer;
				buffer.resize(8192, 0);
				if (!text.empty())
				{
	#if defined(_MSC_VER)
					strncpy_s(buffer.data(), buffer.size(), text.c_str(), _TRUNCATE);
	#else
					std::strncpy(buffer.data(), text.c_str(), buffer.size() - 1);
					buffer.back() = '\0';
	#endif
				}
				if (ImGui::InputTextMultiline("テキスト###Text", buffer.data(), buffer.size(), ImVec2(-1.0f, 70.0f)))
				{
					text = buffer.data();
					ClampRichSpans();
				}
			}
}


namespace ECS
{
	std::string cmp_StringRender::CompactPathForEditor(const std::string& path)
	{
				if (path.empty()) return "Default";
				std::string p = NormalizeSlashes(path);
				const size_t slash = p.find_last_of('/');
				const std::string file = (slash == std::string::npos) ? p : p.substr(slash + 1);
				if (file.size() <= 48) return file;
				return file.substr(0, 45) + "...";
			}
}


namespace ECS
{
	void cmp_StringRender::DrawFontSelector(const char* label, std::string& targetPath, bool allowDefault)
	{
				ImGui::Text("%s", label);
				ImGui::SameLine();
				ImGui::TextDisabled("%s", CompactPathForEditor(targetPath).c_str());

				std::string selectLabel = std::string("Select##") + label;
				if (ImGui::SmallButton(selectLabel.c_str()))
				{
					std::string pick = targetPath;
					if (pick.empty()) pick = "Asset/Font/";
					if (OpenFontFileDialog(pick))
					{
						if (IsSupportedFontPath(pick))
						{
							targetPath = NormalizeSlashes(pick);
							m_editorLastFontLoadFailed = false;
						}
						else
						{
							m_editorLastFontLoadFailed = true;
						}
					}
				}
				if (allowDefault)
				{
					ImGui::SameLine();
					std::string defaultLabel = std::string("Default##") + label;
					if (ImGui::SmallButton(defaultLabel.c_str()))
					{
						targetPath.clear();
						m_editorLastFontLoadFailed = false;
					}
				}
			}
}


namespace ECS
{
	std::string cmp_StringRender::MakeEditorCharLabel(const cmp_StringRender::Utf8Char& ch, int index)
	{
				(void)index;
				std::string visible = ch.bytes;
				if (visible == " ") visible = "␠";
				else if (visible == "\t") visible = "⇥";
				else if (visible == "\r") visible = "↵";
				else if (visible == "\n") visible = "↵";
				if (visible.empty()) visible = "?";
				return visible;
			}
}


namespace ECS
{
	bool cmp_StringRender::IsEditorIndexSelected(int index) const
	{
				int begin = m_editorSelectionBegin;
				int end = m_editorSelectionEnd;
				NormalizeSelection(begin, end);
				return index >= begin && index < end;
			}
}


namespace ECS
{
	void cmp_StringRender::SyncEditorToolFromSelectionIfNeeded(int begin, int end)
	{
				if (!m_editorToolInitialized || m_editorToolSyncBegin != begin || m_editorToolSyncEnd != end)
				{
					ResolvedStyle style;
					if (begin < end)
					{
						style = ResolveStyleAt(begin);
					}
					else
					{
						style.fontPath = fontPath;
						style.fontSize = fontSize;
						style.color = color;
					}

					m_editorToolFontSize = std::max(1.0f, style.fontSize);
					m_editorToolFontPath = NormalizeSlashes(style.fontPath);
					m_editorToolColor = style.color;
					m_editorToolBackgroundColor = style.backgroundColor;
					m_editorToolGradientLeft = style.gradientLeft;
					m_editorToolGradientRight = style.gradientRight;
					m_editorToolGradientStrength = std::clamp(style.gradientStrength, 0.0f, 1.0f);
					m_editorToolGradientAngleDeg = style.gradientAngleDeg;
					m_editorToolGradientRangePx = std::max(0.0f, style.gradientRangePx);
					m_editorToolGradientOffset = style.gradientOffset;
					m_editorToolGradientAnimate = style.gradientAnimate;
					m_editorToolGradientAnimSpeed = style.gradientAnimSpeed;
					m_editorToolGradientColors = style.gradientColors;
					NormalizeGradientColors(m_editorToolGradientColors, m_editorToolGradientLeft, m_editorToolGradientRight);
					m_editorToolInitialized = true;
					m_editorToolSyncBegin = begin;
					m_editorToolSyncEnd = end;
				}
			}
}


namespace ECS
{
	void cmp_StringRender::ApplyToolSizeToSelection()
	{
				RichStyleSpan span;
				span.overrideSize = true;
				span.fontSize = m_editorToolFontSize;
				ApplyRichSpanToSelection(span);
			}
}


namespace ECS
{
	void cmp_StringRender::ApplyToolColorToSelection()
	{
				RichStyleSpan span;
				span.overrideColor = true;
				span.color = m_editorToolColor;
				ApplyRichSpanToSelection(span);
			}
}


namespace ECS
{
	void cmp_StringRender::ApplyToolFontToSelection()
	{
				RichStyleSpan span;
				span.overrideFont = true;
				span.fontPath = NormalizeSlashes(m_editorToolFontPath);
				ApplyRichSpanToSelection(span);
			}
}


namespace ECS
{
	void cmp_StringRender::ApplyToolBackgroundToSelection(bool enabledValue)
	{
				RichStyleSpan span;
				span.setBackground = true;
				span.background = enabledValue;
				span.backgroundColor = m_editorToolBackgroundColor;
				ApplyRichSpanToSelection(span);
			}
}


namespace ECS
{
	void cmp_StringRender::ApplyToolGradientToSelection(bool enabledValue)
	{
				NormalizeGradientColors(m_editorToolGradientColors, m_editorToolGradientLeft, m_editorToolGradientRight);
				RichStyleSpan span;
				span.setGradient = true;
				span.gradient = enabledValue;
				span.gradientLeft = m_editorToolGradientColors.front();
				span.gradientRight = m_editorToolGradientColors.back();
				span.gradientStrength = std::clamp(m_editorToolGradientStrength, 0.0f, 1.0f);
				span.gradientAngleDeg = m_editorToolGradientAngleDeg;
				span.gradientRangePx = std::max(0.0f, m_editorToolGradientRangePx);
				span.gradientOffset = m_editorToolGradientOffset;
				span.gradientAnimate = m_editorToolGradientAnimate;
				span.gradientAnimSpeed = m_editorToolGradientAnimSpeed;
				span.gradientColors = m_editorToolGradientColors;
				ApplyRichSpanToSelection(span);
			}
}


namespace ECS
{
	void cmp_StringRender::DrawRichStylePopup(int charCount)
	{
		int begin = m_editorSelectionBegin;
		int end = m_editorSelectionEnd;
		NormalizeSelection(begin, end);

		ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_Appearing);
		if (!ImGui::BeginPopup("StringRenderRichStylePopup")) return;
		if (begin >= end)
		{
			ImGui::TextDisabled("装飾する範囲を先にドラッグ選択してください。");
			ImGui::EndPopup();
			return;
		}

		SyncEditorToolFromSelectionIfNeeded(begin, end);
		ImGui::Text("選択範囲: %d ～ %d / %d", begin, end, charCount);
		ImGui::Separator();

		EditorRichStyle_TextLook();
		if (ImGui::TreeNodeEx("グラデーション###Gradient", ImGuiTreeNodeFlags_DefaultOpen))
		{
			EditorRichStyle_Gradient();
			ImGui::TreePop();
		}

		ImGui::Separator();
		if (ImGui::Button("Decoration In Selectionをクリア###Clear Decoration In Selection")) ClearRichSpansInSelection();
		ImGui::SameLine();
		if (ImGui::Button("閉じる###Close")) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	// 選択範囲の文字サイズ・フォント・色・下線・背景。
	void cmp_StringRender::EditorRichStyle_TextLook()
	{
		float toolSize = m_editorToolFontSize;
		if (ImGui::DragFloat("サイズ###Size", &toolSize, 0.5f, 1.0f, 256.0f, "%.1f"))
		{
			m_editorToolFontSize = std::max(1.0f, toolSize);
			ApplyToolSizeToSelection();
		}

		ImGui::Text("フォント");
		ImGui::SameLine();
		ImGui::TextDisabled("%s", CompactPathForEditor(m_editorToolFontPath).c_str());
		if (ImGui::SmallButton("Fontを選択##RichFont"))
		{
			std::string pick = m_editorToolFontPath.empty() ? std::string("Asset/Font/") : m_editorToolFontPath;
			if (OpenFontFileDialog(pick))
			{
				m_editorLastFontLoadFailed = !IsSupportedFontPath(pick);
				if (!m_editorLastFontLoadFailed)
				{
					m_editorToolFontPath = NormalizeSlashes(pick);
					ApplyToolFontToSelection();
				}
			}
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("既定 Font##RichFontDefault"))
		{
			m_editorToolFontPath.clear();
			m_editorLastFontLoadFailed = false;
			ApplyToolFontToSelection();
		}

		if (ImGui::ColorEdit4("色###Color", &m_editorToolColor.x, ImGuiColorEditFlags_NoInputs))
			ApplyToolColorToSelection();

		for (const bool underline : { true, false })
		{
			if (!underline) ImGui::SameLine();
			if (ImGui::SmallButton(underline ? "Underline ON" : "Underline OFF"))
			{
				RichStyleSpan span;
				span.setUnderline = true;
				span.underline = underline;
				ApplyRichSpanToSelection(span);
			}
		}

		if (ImGui::ColorEdit4("背景###Background", &m_editorToolBackgroundColor.x, ImGuiColorEditFlags_NoInputs))
			ApplyToolBackgroundToSelection(true);
		if (ImGui::SmallButton("背景ON###Background ON")) ApplyToolBackgroundToSelection(true);
		ImGui::SameLine();
		if (ImGui::SmallButton("背景OFF###Background OFF")) ApplyToolBackgroundToSelection(false);
	}

	// 選択範囲のグラデーション。値を変えたら即座に選択範囲へ適用する。
	void cmp_StringRender::EditorRichStyle_Gradient()
	{
		NormalizeGradientColors(m_editorToolGradientColors, m_editorToolGradientLeft, m_editorToolGradientRight);
		const auto applyGradient = [this]() { ApplyToolGradientToSelection(true); };
		// 色の並びを変えた後は、両端の色を先頭と末尾に合わせる。
		const auto syncGradientEnds = [this]()
		{
			m_editorToolGradientLeft = m_editorToolGradientColors.front();
			m_editorToolGradientRight = m_editorToolGradientColors.back();
		};

		if (ImGui::DragFloat("強度###Strength", &m_editorToolGradientStrength, 0.01f, 0.0f, 1.0f, "%.2f"))
		{
			m_editorToolGradientStrength = std::clamp(m_editorToolGradientStrength, 0.0f, 1.0f);
			applyGradient();
		}
		if (ImGui::DragFloat("方向角度###Direction Angle", &m_editorToolGradientAngleDeg, 1.0f, -360.0f, 360.0f, "%.0f deg"))
			applyGradient();
		if (ImGui::DragFloat("範囲 px###Range px", &m_editorToolGradientRangePx, 1.0f, 0.0f, 4096.0f, "%.0f"))
		{
			m_editorToolGradientRangePx = std::max(0.0f, m_editorToolGradientRangePx);
			applyGradient();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("0=テキスト");
		if (ImGui::DragFloat("オフセット###Offset", &m_editorToolGradientOffset, 0.01f, -10.0f, 10.0f, "%.2f"))
			applyGradient();
		if (ImGui::Checkbox("アニメーション###Animate", &m_editorToolGradientAnimate))
			applyGradient();
		ImGui::SameLine();
		ImGui::SetNextItemWidth(112.0f);
		if (ImGui::DragFloat("速度###Speed", &m_editorToolGradientAnimSpeed, 0.01f, -10.0f, 10.0f, "%.2f"))
			applyGradient();

		static const std::pair<const char*, float> kDirections[] = {
			{ "Left -> Right", 0.0f }, { "Top -> Bottom", 90.0f }, { "Diagonal", 45.0f },
		};
		for (size_t i = 0; i < std::size(kDirections); ++i)
		{
			if (i > 0) ImGui::SameLine();
			if (ImGui::SmallButton(kDirections[i].first))
			{
				m_editorToolGradientAngleDeg = kDirections[i].second;
				applyGradient();
			}
		}

		int colorCount = static_cast<int>(m_editorToolGradientColors.size());
		if (ImGui::DragInt("色数###Color Count", &colorCount, 1.0f, 2, 8))
		{
			colorCount = std::clamp(colorCount, 2, 8);
			if (m_editorToolGradientColors.empty())
				m_editorToolGradientColors = MakeDefaultGradientColors(m_editorToolGradientLeft, m_editorToolGradientRight);
			// 増やした分は末尾の色で埋める。
			const DirectX::XMFLOAT4 last = m_editorToolGradientColors.back();
			m_editorToolGradientColors.resize(static_cast<size_t>(colorCount), last);
			syncGradientEnds();
			applyGradient();
		}

		if (ImGui::SmallButton("虹プリセット###Rainbow Preset"))
		{
			m_editorToolGradientColors = MakeRainbowGradientColors();
			syncGradientEnds();
			applyGradient();
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("2 色プリセット###2 Color Preset"))
		{
			m_editorToolGradientColors = MakeDefaultGradientColors(m_editorToolGradientLeft, m_editorToolGradientRight);
			applyGradient();
		}

		for (size_t i = 0; i < m_editorToolGradientColors.size(); ++i)
		{
			char label[32]{};
			std::snprintf(label, sizeof(label), "Color %d", static_cast<int>(i) + 1);
			if (ImGui::ColorEdit4(label, &m_editorToolGradientColors[i].x, ImGuiColorEditFlags_NoInputs))
			{
				syncGradientEnds();
				applyGradient();
			}
		}

		if (ImGui::SmallButton("グラデーションON###Gradient ON")) applyGradient();
		ImGui::SameLine();
		if (ImGui::SmallButton("グラデーションOFF###Gradient OFF")) ApplyToolGradientToSelection(false);
	}
}


namespace ECS
{
	ImFont* cmp_StringRender::ResolveEditorPreviewFont(const cmp_StringRender::ResolvedStyle& style, float displaySize)
	{
				(void)displaySize;
				// Rich Textの範囲選択プレビューはInspector上の補助表示なので、
				// フォント/サイズごとの動的Bakeを行わない。ここでAddTextに任意サイズを渡すと、
				// ImGui DX12 backend が FontAtlas Texture を更新し、文字サイズ変更中に落ちることがある。
				if (!style.fontPath.empty() && !IsSupportedFontPath(style.fontPath))
				{
					m_editorLastFontLoadFailed = true;
				}
				return ImGui::GetFont();
			}
}


namespace ECS
{
	int cmp_StringRender::HitTestRichEditorIndex(const std::vector<cmp_StringRender::EditorGlyphBox>& boxes, const ImVec2& mouse, int charCount) const
	{
				if (boxes.empty()) return 0;

				for (const auto& box : boxes)
				{
					if (mouse.y < box.min.y || mouse.y > box.max.y) continue;
					const float mid = (box.min.x + box.max.x) * 0.5f;
					if (mouse.x < mid) return std::clamp(box.index, 0, charCount);
					if (mouse.x <= box.max.x) return std::clamp(box.index + 1, 0, charCount);
				}

				for (int i = static_cast<int>(boxes.size()) - 1; i >= 0; --i)
				{
					const auto& box = boxes[static_cast<size_t>(i)];
					if (mouse.y >= box.min.y && mouse.y <= box.max.y)
					{
						return mouse.x < box.min.x ? std::clamp(box.index, 0, charCount) : std::clamp(box.index + 1, 0, charCount);
					}
				}

				if (mouse.y < boxes.front().min.y) return 0;
				return charCount;
			}
}


namespace ECS
{
	// 文字ごとの表示枠を折り返し付きで並べる。styles には各枠の解決済みスタイルを同じ順で入れる
	// (描画時に文字ごとのスタイル解決を何度も繰り返さないため)。
	void cmp_StringRender::LayoutRichEditorGlyphs(const std::vector<cmp_StringRender::Utf8Char>& chars, float maxLineWidth, float padding,
		std::vector<EditorGlyphBox>& boxes, std::vector<ResolvedStyle>& styles, float& outMaxUsedX, float& outBottom)
	{
		const float editorFontSize = ImGui::GetFontSize();
		const float baseLineHeight = std::max(18.0f, editorFontSize + 6.0f);
		boxes.reserve(chars.size());
		styles.reserve(chars.size());
		float x = padding;
		float y = padding;
		float lineHeight = baseLineHeight;
		float maxUsedX = 0.0f;
		const auto newLine = [&](float nextLineHeight)
		{
			maxUsedX = std::max(maxUsedX, x);
			x = padding;
			y += lineHeight;
			lineHeight = nextLineHeight;
		};

		for (int i = 0; i < static_cast<int>(chars.size()); ++i)
		{
			const auto& ch = chars[static_cast<size_t>(i)];
			ResolvedStyle style = ResolveStyleAt(i);
			ImFont* editorFont = ResolveEditorPreviewFont(style, editorFontSize);
			if (ch.bytes == "\r") continue;

			EditorGlyphBox box;
			box.index = i;
			box.font = editorFont;
			box.fontSize = editorFontSize;
			if (ch.bytes == "\n")
			{
				box.min = ImVec2(x, y);
				box.max = ImVec2(x + 8.0f, y + lineHeight);
				box.textPos = ImVec2(x, y + std::max(0.0f, (lineHeight - editorFontSize) * 0.5f));
				box.lineY = y;
				box.lineHeight = lineHeight;
				boxes.push_back(box);
				styles.push_back(std::move(style));
				newLine(baseLineHeight);
				continue;
			}

			const char* b = ch.bytes.c_str();
			const char* e = b + ch.bytes.size();
			ImVec2 sz = editorFont ? editorFont->CalcTextSizeA(editorFontSize, FLT_MAX, 0.0f, b, e) : ImGui::CalcTextSize(b, e);
			if (ch.bytes == " ") sz.x = std::max(sz.x, editorFontSize * 0.33f);
			if (ch.bytes == "\t") sz.x = std::max(sz.x, editorFontSize * 1.25f);
			sz.y = std::max(sz.y, editorFontSize);
			if (x > padding && x + sz.x > maxLineWidth + padding) newLine(std::max(baseLineHeight, sz.y + 6.0f));
			lineHeight = std::max(lineHeight, sz.y + 6.0f);

			const float width = std::max(1.0f, sz.x);
			box.min = ImVec2(x, y);
			box.max = ImVec2(x + width, y + lineHeight);
			box.textPos = ImVec2(x, y + std::max(0.0f, (lineHeight - sz.y) * 0.5f));
			box.lineY = y;
			box.lineHeight = lineHeight;
			boxes.push_back(box);
			styles.push_back(std::move(style));
			x += width;
			maxUsedX = std::max(maxUsedX, x);
		}
		outMaxUsedX = maxUsedX;
		outBottom = y + lineHeight;
	}

	// 左ドラッグで範囲選択、右クリックで装飾ポップアップ (選択外なら1文字を選び直す)。
	void cmp_StringRender::HandleRichEditorSelectionInput(const std::vector<EditorGlyphBox>& boxes, const ImVec2& localMouse, bool hovered, int charCount)
	{
		const auto invalidateToolSync = [this]()
		{
			m_editorToolSyncBegin = -1;
			m_editorToolSyncEnd = -1;
		};
		if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			const int hit = HitTestRichEditorIndex(boxes, localMouse, charCount);
			m_editorSelectionBegin = hit;
			m_editorSelectionEnd = hit;
			m_editorDraggingSelection = true;
			invalidateToolSync();
		}
		if (m_editorDraggingSelection && ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			m_editorSelectionEnd = HitTestRichEditorIndex(boxes, localMouse, charCount);
			invalidateToolSync();
		}
		if (m_editorDraggingSelection && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_editorDraggingSelection = false;

		if (!hovered || !ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return;
		int begin = m_editorSelectionBegin;
		int end = m_editorSelectionEnd;
		NormalizeSelection(begin, end);
		const int hit = HitTestRichEditorIndex(boxes, localMouse, charCount);
		if (!(hit >= begin && hit <= end) || begin == end)
		{
			m_editorSelectionBegin = std::clamp(hit, 0, charCount);
			m_editorSelectionEnd = std::clamp(hit + 1, 0, charCount);
			invalidateToolSync();
		}
		ImGui::OpenPopup("StringRenderRichStylePopup");
	}

	void cmp_StringRender::DrawRichTextRangeSelector(const std::vector<cmp_StringRender::Utf8Char>& chars)
	{
		const int charCount = static_cast<int>(chars.size());
		const float editorWidth = std::max(64.0f, ImGui::GetContentRegionAvail().x);
		constexpr float padding = 6.0f;
		m_editorLastFontLoadFailed = false;

		std::vector<EditorGlyphBox> boxes;
		std::vector<ResolvedStyle> styles;
		float maxUsedX = 0.0f;
		float bottom = 0.0f;
		LayoutRichEditorGlyphs(chars, std::max(16.0f, editorWidth - padding * 2.0f), padding, boxes, styles, maxUsedX, bottom);

		const float contentHeight = std::max(88.0f, bottom + padding);
		ImGui::BeginChild("RichTextRangeSelectorChild", ImVec2(-1.0f, std::min(132.0f, contentHeight + 6.0f)), true, ImGuiWindowFlags_HorizontalScrollbar);
		const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
		const ImVec2 canvasSize(std::max(editorWidth, maxUsedX + padding), contentHeight);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 canvasMax(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y);
		drawList->AddRectFilled(canvasPos, canvasMax, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
		drawList->AddRect(canvasPos, canvasMax, ImGui::GetColorU32(ImGuiCol_Border), 4.0f);

		ImGui::InvisibleButton("RichTextRangeSelectorCanvas", canvasSize);
		const bool hovered = ImGui::IsItemHovered();
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		HandleRichEditorSelectionInput(boxes, ImVec2(mouse.x - canvasPos.x, mouse.y - canvasPos.y), hovered, charCount);

		int begin = m_editorSelectionBegin;
		int end = m_editorSelectionEnd;
		NormalizeSelection(begin, end);
		const auto toScreen = [&](float x, float y) { return ImVec2(canvasPos.x + x, canvasPos.y + y); };
		const auto isTextBox = [&](const EditorGlyphBox& box)
		{
			if (box.index < 0 || box.index >= charCount) return false;
			const auto& bytes = chars[static_cast<size_t>(box.index)].bytes;
			return bytes != "\n" && bytes != "\r";
		};

		// 選択範囲 → 背景色 → 文字 (グラデーション・下線) の順に重ねる。
		if (begin < end)
		{
			const ImU32 selectionColor = ImGui::GetColorU32(ImVec4(0.25f, 0.45f, 0.95f, 0.45f));
			for (const auto& box : boxes)
			{
				if (box.index < begin || box.index >= end) continue;
				drawList->AddRectFilled(toScreen(box.min.x, box.min.y + 1.0f), toScreen(box.max.x, box.max.y - 1.0f), selectionColor, 2.0f);
			}
		}
		for (size_t bi = 0; bi < boxes.size(); ++bi)
		{
			const auto& box = boxes[bi];
			if (!isTextBox(box) || !styles[bi].background) continue;
			drawList->AddRectFilled(toScreen(box.min.x - 1.0f, box.min.y + 2.0f), toScreen(box.max.x + 1.0f, box.max.y - 2.0f),
				ToEditorImU32(styles[bi].backgroundColor), 2.0f);
		}

		const float gradientTotalW = std::max(1.0f, maxUsedX - padding);
		const float gradientTotalH = std::max(1.0f, contentHeight - padding * 2.0f);
		const float timeSeconds = ImGui::GetCurrentContext() ? static_cast<float>(ImGui::GetTime()) : 0.0f;
		for (size_t bi = 0; bi < boxes.size(); ++bi)
		{
			const auto& box = boxes[bi];
			if (!isTextBox(box)) continue;
			const ResolvedStyle& style = styles[bi];
			const auto& bytes = chars[static_cast<size_t>(box.index)].bytes;
			const char* b = bytes.c_str();
			const char* e = b + bytes.size();
			const ImVec2 textPos = toScreen(box.textPos.x, box.textPos.y);
			ImFont* drawFont = box.font ? box.font : ImGui::GetFont();
			const float centerY = ((box.min.y + box.max.y) * 0.5f) - padding;

			if (style.gradient)
			{
				// 文字を縦に細切りにして、切れごとにグラデーションの色を変えて描く。
				const float boxWidth = std::max(1.0f, box.max.x - box.min.x);
				const int sliceCount = std::clamp(static_cast<int>(boxWidth / 4.0f) + 1, 2, 18);
				for (int si = 0; si < sliceCount; ++si)
				{
					const float x0 = box.min.x + boxWidth * static_cast<float>(si) / static_cast<float>(sliceCount);
					const float x1 = box.min.x + boxWidth * static_cast<float>(si + 1) / static_cast<float>(sliceCount);
					const DirectX::XMFLOAT4 col = EvaluateGradientColorAt(style, ((x0 + x1) * 0.5f) - padding, centerY, gradientTotalW, gradientTotalH, timeSeconds);
					drawList->PushClipRect(toScreen(x0, box.min.y), toScreen(x1 + 1.0f, box.max.y), true);
					drawList->AddText(drawFont, box.fontSize, textPos, ToEditorImU32(col), b, e);
					drawList->PopClipRect();
				}
			}
			else
			{
				drawList->AddText(drawFont, box.fontSize, textPos, ToEditorImU32(style.color), b, e);
			}

			if (style.underline)
			{
				const float uy = canvasPos.y + box.max.y - 5.0f;
				const DirectX::XMFLOAT4 lineColor = EvaluateGradientColorAt(
					style, ((box.min.x + box.max.x) * 0.5f) - padding, centerY, gradientTotalW, gradientTotalH, timeSeconds);
				drawList->AddLine(ImVec2(canvasPos.x + box.min.x, uy), ImVec2(canvasPos.x + box.max.x, uy), ToEditorImU32(lineColor), 1.5f);
			}
		}

		if (chars.empty())
			drawList->AddText(toScreen(padding, padding), ImGui::GetColorU32(ImGuiCol_TextDisabled), "No text.");
		DrawRichStylePopup(charCount);
		ImGui::EndChild();
	}
}


namespace ECS
{
	void cmp_StringRender::DrawRichTextEditor()
	{
				ImGui::Separator();
				if (!ImGui::CollapsingHeader("Rich テキスト / 範囲 Style###Rich Text / Range Style", ImGuiTreeNodeFlags_DefaultOpen))
				{
					return;
				}

				std::vector<cmp_StringRender::Utf8Char> chars = SplitUtf8Text(text);
				ClampRichSpans();
				const int count = static_cast<int>(chars.size());

				ImGui::Checkbox("有効化##RichTextEnabled", &richTextEnabled);
				ImGui::SameLine();
				if (ImGui::SmallButton("Allを選択###Select All"))
				{
					m_editorSelectionBegin = 0;
					m_editorSelectionEnd = count;
					m_editorToolSyncBegin = -1;
					m_editorToolSyncEnd = -1;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("スタイル...###Style..."))
				{
					ImGui::OpenPopup("StringRenderRichStylePopup");
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Allをクリア###Clear All"))
				{
					richSpans.clear();
					richTextEnabled = false;
				}

				int begin = m_editorSelectionBegin;
				int end = m_editorSelectionEnd;
				NormalizeSelection(begin, end);
				ImGui::TextDisabled("プレビュー上でドラッグして範囲を選択します。右クリックで装飾します。選択: %d-%d / %d  範囲数: %d", begin, end, count, static_cast<int>(richSpans.size()));

				DrawRichStylePopup(count);
				DrawRichTextRangeSelector(chars);

				if (ImGui::TreeNode("手動範囲###Manual Range"))
				{
					int sel[2]{ m_editorSelectionBegin, m_editorSelectionEnd };
					if (ImGui::DragInt2("Begin/終了###Begin/End", sel, 1.0f, 0, count))
					{
						m_editorSelectionBegin = sel[0];
						m_editorSelectionEnd = sel[1];
						NormalizeSelection(m_editorSelectionBegin, m_editorSelectionEnd);
						m_editorToolSyncBegin = -1;
						m_editorToolSyncEnd = -1;
					}
					if (ImGui::SmallButton("Decoration In Selectionをクリア###Clear Decoration In Selection"))
					{
						ClearRichSpansInSelection();
					}
					ImGui::TreePop();
				}
			}
}


namespace ECS
{
	void cmp_StringRender::DrawWholeTextGradientEditor()
	{
				if (!ImGui::CollapsingHeader("テキスト全体のグラデーション###Whole Text Gradient"))
				{
					return;
				}

				NormalizeGradientColors(gradientColors, gradientLeft, gradientRight);
				ImGui::Checkbox("全体へのグラデーションを有効化###Enable Whole Gradient", &gradient);
				ImGui::DragFloat("全体強度###Whole Strength", &gradientStrength, 0.01f, 0.0f, 1.0f, "%.2f");
				gradientStrength = std::clamp(gradientStrength, 0.0f, 1.0f);
				ImGui::DragFloat("全体方向角度###Whole Direction Angle", &gradientAngleDeg, 1.0f, -360.0f, 360.0f, "%.0f deg");
				ImGui::DragFloat("全体範囲 px###Whole Range px", &gradientRangePx, 1.0f, 0.0f, 4096.0f, "%.0f");
				gradientRangePx = std::max(0.0f, gradientRangePx);
				ImGui::DragFloat("全体オフセット###Whole Offset", &gradientOffset, 0.01f, -10.0f, 10.0f, "%.2f");
				ImGui::Checkbox("全体アニメーション###Whole Animate", &gradientAnimate);
				ImGui::SameLine();
				ImGui::SetNextItemWidth(112.0f);
				ImGui::DragFloat("全体速度###Whole Speed", &gradientAnimSpeed, 0.01f, -10.0f, 10.0f, "%.2f");

				if (ImGui::SmallButton("全体虹プリセット###Whole Rainbow Preset"))
				{
					gradientColors = MakeRainbowGradientColors();
					gradientLeft = gradientColors.front();
					gradientRight = gradientColors.back();
					gradient = true;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("全体 2 色プリセット###Whole 2 Color Preset"))
				{
					gradientColors = MakeDefaultGradientColors(gradientLeft, gradientRight);
					gradient = true;
				}

				int colorCount = static_cast<int>(gradientColors.size());
				if (ImGui::DragInt("全体色数###Whole Color Count", &colorCount, 1.0f, 2, 8))
				{
					colorCount = std::clamp(colorCount, 2, 8);
					if (static_cast<int>(gradientColors.size()) < colorCount)
					{
						const DirectX::XMFLOAT4 last = gradientColors.empty() ? gradientRight : gradientColors.back();
						gradientColors.resize(static_cast<size_t>(colorCount), last);
					}
					else
					{
						gradientColors.resize(static_cast<size_t>(colorCount));
					}
					NormalizeGradientColors(gradientColors, gradientLeft, gradientRight);
				}

				for (int i = 0; i < static_cast<int>(gradientColors.size()); ++i)
				{
					float stopColor[4]{ gradientColors[static_cast<size_t>(i)].x, gradientColors[static_cast<size_t>(i)].y, gradientColors[static_cast<size_t>(i)].z, gradientColors[static_cast<size_t>(i)].w };
					char label[40]{};
	#if defined(_MSC_VER)
					sprintf_s(label, sizeof(label), "Whole Color %d", i + 1);
	#else
					std::snprintf(label, sizeof(label), "Whole Color %d", i + 1);
	#endif
					if (ImGui::ColorEdit4(label, stopColor))
					{
						gradientColors[static_cast<size_t>(i)] = { stopColor[0], stopColor[1], stopColor[2], stopColor[3] };
						gradientLeft = gradientColors.front();
						gradientRight = gradientColors.back();
					}
				}
			}
}
