#include "Pch.h"
#include "Scr/Common/Ui/cmp_CurvedUi2D.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_CurvedUi2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["useOffscreenWarp"] = useOffscreenWarp;
	json["centerX"] = centerX;
	json["curveDepth"] = curveDepth;
	json["halfWidth"] = halfWidth;
	json["rotateWithTangent"] = rotateWithTangent;
	json["rotationScale"] = rotationScale;
	json["curveSkew"] = curveSkew;
	json["linearRise"] = linearRise;
	json["waveAmplitude"] = waveAmplitude;
	json["waveFrequency"] = waveFrequency;
	json["wavePhase"] = wavePhase;
	json["thicknessWave"] = thicknessWave;
	json["thicknessWaveFrequency"] = thicknessWaveFrequency;
	json["thicknessWavePhase"] = thicknessWavePhase;
	json["thicknessLeft"] = thicknessLeft;
	json["thicknessRight"] = thicknessRight;
	json["thicknessPower"] = thicknessPower;
	json["waistPosition"] = waistPosition;
	json["waistDepth"] = waistDepth;
	json["waistWidth"] = waistWidth;
	json["thicknessAnchor"] = thicknessAnchor;
	json["warpAnchorY"] = warpAnchorY;
	json["applyThicknessToText"] = applyThicknessToText;
	json["sliceCount"] = sliceCount;
	json["textSlicePixels"] = textSlicePixels;
	json["textSliceMax"] = textSliceMax;
}

void ECS::cmp_CurvedUi2D::LoadData(const Json& json)
{
	if (!json.is_object()) return;
	enabled = json.value("enabled", enabled);
	useOffscreenWarp = json.value("useOffscreenWarp", useOffscreenWarp);
	centerX = json.value("centerX", centerX);
	curveDepth = json.value("curveDepth", curveDepth);
	halfWidth = json.value("halfWidth", halfWidth);
	rotateWithTangent = json.value("rotateWithTangent", rotateWithTangent);
	rotationScale = json.value("rotationScale", rotationScale);
	curveSkew = json.value("curveSkew", curveSkew);
	linearRise = json.value("linearRise", linearRise);
	waveAmplitude = json.value("waveAmplitude", waveAmplitude);
	waveFrequency = json.value("waveFrequency", waveFrequency);
	wavePhase = json.value("wavePhase", wavePhase);
	thicknessWave = json.value("thicknessWave", thicknessWave);
	thicknessWaveFrequency = json.value("thicknessWaveFrequency", thicknessWaveFrequency);
	thicknessWavePhase = json.value("thicknessWavePhase", thicknessWavePhase);
	thicknessLeft = json.value("thicknessLeft", thicknessLeft);
	thicknessRight = json.value("thicknessRight", thicknessRight);
	thicknessPower = json.value("thicknessPower", thicknessPower);
	waistPosition = json.value("waistPosition", waistPosition);
	waistDepth = json.value("waistDepth", waistDepth);
	waistWidth = json.value("waistWidth", waistWidth);
	thicknessAnchor = json.value("thicknessAnchor", thicknessAnchor);
	warpAnchorY = json.value("warpAnchorY", warpAnchorY);
	applyThicknessToText = json.value("applyThicknessToText", applyThicknessToText);
	sliceCount = json.value("sliceCount", sliceCount);
	textSlicePixels = json.value("textSlicePixels", textSlicePixels);
	textSliceMax = json.value("textSliceMax", textSliceMax);
	Sanitize();
}

void ECS::cmp_CurvedUi2D::ExposeToEditor()
{
	Sanitize();
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::Checkbox("オフスクリーンワープを使用###Use Offscreen Warp", &useOffscreenWarp);
	ImGui::TextWrapped("ONで一度オフスクリーンへ描いてからピクセル単位で歪めます。文字の内部まで曲がるのはこちらです。OFFは短冊分割の旧方式で、傾くだけで文字自体は曲がりません。");
	ImGui::TextWrapped("画像は横スライス、文字は1文字ずつ弧へ乗せます。帯と文字に同じ値を入れると必ず同じ弧に揃います。");
	ImGui::DragFloat("中央 X###Center X", &centerX, 1.0f, -8000.0f, 8000.0f, "%.0f");
	ImGui::TextDisabled("弧の頂点のX。画面中心が0です。");
	ImGui::DragFloat("カーブ深さ###Curve Depth", &curveDepth, 1.0f, -4000.0f, 4000.0f, "%.0f px");
	ImGui::TextDisabled("Half Width だけ離れた位置での下がり量。マイナスで谷になります。");
	ImGui::DragFloat("半分幅###Half Width", &halfWidth, 2.0f, 1.0f, 8000.0f, "%.0f px");
	ImGui::Checkbox("回転付き Tangent###Rotate With Tangent", &rotateWithTangent);
	ImGui::DragFloat("回転拡大率###Rotation Scale", &rotationScale, 0.01f, -4.0f, 4.0f, "%.2f");
	ImGui::SliderInt("スライス数###Slice Count", &sliceCount, 1, 128);
	ImGui::TextDisabled("画像用の分割数。太さを変える時は多めにすると縁が滑らかになります。");
	ImGui::DragFloat("テキストスライスピクセル###Text Slice Pixels", &textSlicePixels, 0.5f, 1.0f, 200.0f, "%.1f px");
	ImGui::SliderInt("テキストスライス最大###Text Slice Max", &textSliceMax, 1, 64);
	ImGui::TextDisabled("文字1つを何pxごとに切って曲げるか。大きくすると曲がらず傾くだけになります。");
	ImGui::SliderFloat("カーブ Skew###Curve Skew", &curveSkew, -1.0f, 1.0f, "%.2f");
	ImGui::TextDisabled("弧の左右の偏り。プラスで右側がより強く曲がります。");
	ImGui::DragFloat("直線的に上昇###Linear Rise", &linearRise, 1.0f, -4000.0f, 4000.0f, "%.0f px");
	ImGui::TextDisabled("プラスで左端が持ち上がります。弧だけだと単調なので、まず全体を斜めに振ります。");
	ImGui::DragFloat("波の振幅###Wave Amplitude", &waveAmplitude, 0.5f, -1000.0f, 1000.0f, "%.1f px");
	ImGui::SliderFloat("波周波数###Wave Frequency", &waveFrequency, 0.0f, 12.0f, "%.2f");
	ImGui::SliderFloat("波の位相###Wave Phase", &wavePhase, -12.0f, 12.0f, "%.2f");
	ImGui::TextDisabled("弧の上に重ねるうねり。ところどころ曲がって見せる用です。");

	ImGui::SeparatorText("太さの強弱");
	ImGui::SliderFloat("太さ左###Thickness Left", &thicknessLeft, 0.0f, 8.0f, "%.2f");
	ImGui::SliderFloat("太さ右###Thickness Right", &thicknessRight, 0.0f, 8.0f, "%.2f");
	ImGui::SliderFloat("太さ強さ###Thickness Power", &thicknessPower, 0.05f, 8.0f, "%.2f");
	ImGui::TextDisabled("1で直線的。大きいほど太さが長く残ってから一気に細くなります。");
	ImGui::SliderFloat("腰位置###Waist Position", &waistPosition, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("腰深さ###Waist Depth", &waistDepth, 0.0f, 0.95f, "%.2f");
	ImGui::SliderFloat("腰幅###Waist Width", &waistWidth, 0.01f, 2.0f, "%.2f");
	ImGui::SliderFloat("太さ波###Thickness Wave", &thicknessWave, -0.95f, 0.95f, "%.2f");
	ImGui::SliderFloat("太さ波 Freq###Thickness Wave Freq", &thicknessWaveFrequency, 0.0f, 12.0f, "%.2f");
	ImGui::SliderFloat("太さ波 Phase###Thickness Wave Phase", &thicknessWavePhase, -12.0f, 12.0f, "%.2f");
	ImGui::TextDisabled("太さのうねり。ところどころ太く細くします。");
	ImGui::TextDisabled("くびれ。左端0・右端1の位置に、depthだけ食い込ませます。");
	ImGui::DragFloat("ワープ基準点Y###Warp Anchor Y", &warpAnchorY, 1.0f, -8000.0f, 8000.0f, "%.0f");
	ImGui::TextDisabled("オフスクリーン方式で縦に伸縮する基準線。帯のYに合わせます。");
	ImGui::SliderFloat("太さ Anchor###Thickness Anchor", &thicknessAnchor, -1.0f, 1.0f, "%.2f");
	ImGui::TextDisabled("細る時に残す辺。0で中心、-1で上端、+1で下端。");
	ImGui::Checkbox("テキストの太さを反映###Apply Thickness To Text", &applyThicknessToText);

	ImGui::SeparatorText("プレビュー");
	for (int k = 0; k <= 8; ++k)
	{
		const float u = static_cast<float>(k) / 8.0f;
		const float x = centerX + halfWidth * (u * 2.0f - 1.0f);
		ImGui::Text("u=%.2f / x=%+7.0f / Yオフセット=%+7.1f / 角度=%+6.1f° / 厚み×%.2f",
			u, x, ResolveOffsetY(x), DirectX::XMConvertToDegrees(ResolveAngle(x)),
			ResolveThickness(x));
	}
	Sanitize();
}

// 登録キーはマクロ引数をそのまま文字列化したものになる。
// ここで ECS:: を付けると "ECS::cmp_CurvedUi2D" で登録されてしまい、
// SceneのJSONにある "cmp_CurvedUi2D" と一致しなくなる。
// 一致しないコンポーネントは解決待ちのまま残り続け、
// BaseScene::IsTransitionVisualContentReady() が永久にfalseを返してSceneが表示されない。
// 他のUIコンポーネントと同じく、必ず名前空間なしの型名を渡すこと。
namespace HRGen_cmp_CurvedUi2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_CurvedUi2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 615;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_CurvedUi2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_CurvedUi2D>(e))
		{
			w.Emplace<ECS::cmp_CurvedUi2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_CurvedUi2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_CurvedUi2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_CurvedUi2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_CurvedUi2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_CurvedUi2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_CurvedUi2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_CurvedUi2D,
		HRGen_cmp_CurvedUi2D::kCategory,
		HRGen_cmp_CurvedUi2D::kOrder,
		&HRGen_cmp_CurvedUi2D::Has,
		&HRGen_cmp_CurvedUi2D::Add,
		&HRGen_cmp_CurvedUi2D::Remove,
		&HRGen_cmp_CurvedUi2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_CurvedUi2D::kTypeKey,
		HRGen_cmp_CurvedUi2D::kOrder,
		ownerId,
		&HRGen_cmp_CurvedUi2D::Has,
		&HRGen_cmp_CurvedUi2D::Add,
		&HRGen_cmp_CurvedUi2D::SaveMain,
		&HRGen_cmp_CurvedUi2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_CurvedUi2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_CurvedUi2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
