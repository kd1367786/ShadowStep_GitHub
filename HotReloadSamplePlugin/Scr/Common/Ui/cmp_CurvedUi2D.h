#pragma once

#include <algorithm>
#include <cmath>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 2D UIを弧に沿わせて描く。ペルソナのヘッダーのような湾曲した帯を作るためのもの。
	//
	// cmp_SpriteRenderer に付けると、画像を横方向へ sliceCount 枚に切り分け、
	// 各スライスのUVを切り出して曲線上へ並べ直す。
	// cmp_StringRender に付けると、1文字ずつ同じ曲線へ乗せて傾ける。
	//
	// 曲線は「画面中心原点・1単位=1px・+Yが上」の2D空間で定義する。
	// Entityのローカル座標ではなく最終的な2D位置で評価するので、
	// 同じ数値を入れた帯と文字は必ず同じ弧に乗る。
	//
	// オフスクリーンのレンダーターゲットもピクセルシェーダーも使わない。
	// SpriteShader::DrawRegion へUVと行列を渡し直すだけなので、
	// このコンポーネントを持たないUIは今までと1命令も変わらない経路を通る。
	struct cmp_CurvedUi2D : public IComponent
	{
		bool enabled = true;

		// 歪ませ方の切り替え。
		//  true  … 対象UIを一度オフスクリーンへ描いてから、ピクセル単位で歪めて合成する。
		//          帯も文字もまったく同じ関数で曲がるので、文字の内部まで連続的に曲がる。
		//  false … 画像を短冊に切り、文字を1文字ずつ曲線へ乗せる旧方式。
		//          オフスクリーンが使えない環境向けの逃げ道として残してある。
		bool useOffscreenWarp = true;

		// 弧の頂点のX座標。画面中心が0。
		float centerX = 0.0f;
		// centerXから halfWidth だけ離れた位置で、弧が何px下がるか。
		// プラスで両端が下がり、中央がいちばん高くなる。
		float curveDepth = 90.0f;
		// 曲線の基準半幅。小さくするほど急な弧になる。
		// 帯の左端が centerX - halfWidth、右端が centerX + halfWidth に来るように合わせる。
		float halfWidth = 640.0f;
		// 弧の左右の偏り。0で左右対称、プラスで右側がより強く曲がる。
		float curveSkew = 0.25f;
		// 直線的な傾き。プラスで左端が持ち上がり、右端が下がる。
		// 単調な弧だけだと「弧すぎる」ので、まず全体を斜めに振ってから弧を足す。
		float linearRise = 60.0f;
		// ところどころの起伏。弧の上にうねりを重ねて、単調さを消す。
		float waveAmplitude = 16.0f;
		float waveFrequency = 2.2f;
		float wavePhase = 0.6f;

		// ---- 太さの強弱 ----
		// 帯の左端と右端での太さ倍率。左を太く右を細くすると流れが出る。
		float thicknessLeft = 1.45f;
		float thicknessRight = 0.35f;
		// 細りかたの効き。1で直線的、大きくすると左側の太さが長く残ってから一気に細くなる。
		float thicknessPower = 1.35f;
		// くびれ。位置は左端0・右端1で、depthだけ細くなる。
		float waistPosition = 0.62f;
		float waistDepth = 0.22f;
		float waistWidth = 0.16f;
		// 太さのうねり。テーパーの上に重ねて、ところどころ太く細くする。
		float thicknessWave = 0.20f;
		float thicknessWaveFrequency = 2.6f;
		float thicknessWavePhase = 0.0f;
		// 細る時にどの辺を残すか。0で中心、-1で上端、+1で下端を保つ。
		float thicknessAnchor = 0.0f;
		// オフスクリーン方式で縦に伸縮する時の基準線。2D座標のY。
		// 帯の中心（セレクトラインのY）に合わせると、帯を軸に太さが変わる。
		float warpAnchorY = 250.0f;
		// 文字にも同じ太さの流れを掛ける。
		// 帯は高さだけ細らせるが、文字は潰れると読めなくなるので縦横まとめて拡縮する。
		bool applyThicknessToText = true;

		// 接線に沿ってスライスと文字を傾ける。OFFなら位置だけ動かす。
		bool rotateWithTangent = true;
		// 傾きの強さ。1.0で接線どおり。
		float rotationScale = 1.0f;

		// 画像を横に何枚へ割るか。多いほど滑らかだが描画回数も増える。
		int sliceCount = 24;

		// 文字を切り分ける時の、1ストリップの目安の幅(px)。
		// 帯と同じで、切って初めて文字そのものが曲がる。
		// 1文字を丸ごと1枚で描くと、傾くだけで曲がらないので帯と揃わない。
		float textSlicePixels = 8.0f;
		// 1文字あたりのストリップ数の上限。
		int textSliceMax = 24;

		// 弧の縦方向のずれ。2D空間は+Yが上なので、下げる時はマイナスを返す。
		// 二次項が基本の弧、三次項が左右の偏り。curveSkewで片側だけ強く曲げられる。
		float ResolveOffsetY(float x) const
		{
			const float half = (std::max)(std::fabs(halfWidth), 1.0f);
			const float t = (x - centerX) / half;
			const float rise = -linearRise * t;
			const float arc = -curveDepth * (t * t + curveSkew * t * t * t);
			const float wave = waveAmplitude *
				std::sin(waveFrequency * 3.14159265f * t + wavePhase);
			return rise + arc + wave;
		}

		// 接線の角度。ResolveOffsetY の微分から求める。
		float ResolveAngle(float x) const
		{
			if (!rotateWithTangent) return 0.0f;
			const float half = (std::max)(std::fabs(halfWidth), 1.0f);
			const float t = (x - centerX) / half;
			const float k = waveFrequency * 3.14159265f;
			const float slope = (-linearRise
				- curveDepth * (2.0f * t + 3.0f * curveSkew * t * t)
				+ waveAmplitude * k * std::cos(k * t + wavePhase)) / half;
			return std::atan(slope) * rotationScale;
		}

		// 帯の左端を0、右端を1とした位置。太さはこの位置で決める。
		float ResolveSpan01(float x) const
		{
			const float half = (std::max)(std::fabs(halfWidth), 1.0f);
			return std::clamp(0.5f + (x - centerX) / (2.0f * half), 0.0f, 1.0f);
		}

		// 太さ倍率。左右のテーパーに、ガウス型のくびれを掛ける。
		float ResolveThickness(float x) const
		{
			const float u = ResolveSpan01(x);
			const float shaped = std::pow(u, (std::max)(thicknessPower, 0.01f));
			const float taper = thicknessLeft + (thicknessRight - thicknessLeft) * shaped;

			const float w = (std::max)(waistWidth, 0.01f);
			const float d = (u - waistPosition) / w;
			const float waist = 1.0f - waistDepth * std::exp(-0.5f * d * d);

			// ところどころ太く細くするうねり。
			const float ripple = 1.0f + thicknessWave *
				std::sin(thicknessWaveFrequency * 3.14159265f * u + thicknessWavePhase);

			return (std::max)(taper * waist * ripple, 0.0f);
		}

		// 2D空間の点(cx, cy)を中心として、その場で回してから弧へ乗せる行列。
		// 描画側は元のワールド行列にこれを掛けるだけでよい。
		DirectX::XMMATRIX BuildMatrix(float cx, float cy) const
		{
			const float angle = ResolveAngle(cx);
			const float offsetY = ResolveOffsetY(cx);
			return DirectX::XMMatrixTranslation(-cx, -cy, 0.0f)
				* DirectX::XMMatrixRotationZ(angle)
				* DirectX::XMMatrixTranslation(cx, cy + offsetY, 0.0f);
		}

		// 文字列全体へ掛ける倍率。applyThicknessToText がOFFなら1.0。
		// 1文字ずつ別々に拡縮すると字間が崩れるので、文字列の基準点で一度だけ決める。
		float ResolveTextScale(float anchorX) const
		{
			return applyThicknessToText ? ResolveThickness(anchorX) : 1.0f;
		}

		int SliceCountSafe() const { return std::clamp(sliceCount, 1, 128); }

		// 幅 widthPx の文字を何枚に切るか。
		int ResolveTextSliceCount(float widthPx) const
		{
			if (!std::isfinite(widthPx) || widthPx <= 0.0f) return 1;
			const float step = (std::max)(textSlicePixels, 1.0f);
			const int wanted = static_cast<int>(widthPx / step) + 1;
			return std::clamp(wanted, 1, std::clamp(textSliceMax, 1, 64));
		}

		void Sanitize()
		{
			if (!std::isfinite(centerX)) centerX = 0.0f;
			centerX = std::clamp(centerX, -8000.0f, 8000.0f);
			if (!std::isfinite(curveDepth)) curveDepth = 90.0f;
			curveDepth = std::clamp(curveDepth, -4000.0f, 4000.0f);
			if (!std::isfinite(halfWidth)) halfWidth = 640.0f;
			halfWidth = std::clamp(halfWidth, 1.0f, 8000.0f);
			if (!std::isfinite(curveSkew)) curveSkew = 0.0f;
			curveSkew = std::clamp(curveSkew, -1.0f, 1.0f);
			if (!std::isfinite(linearRise)) linearRise = 0.0f;
			linearRise = std::clamp(linearRise, -4000.0f, 4000.0f);
			if (!std::isfinite(waveAmplitude)) waveAmplitude = 0.0f;
			waveAmplitude = std::clamp(waveAmplitude, -1000.0f, 1000.0f);
			if (!std::isfinite(waveFrequency)) waveFrequency = 2.2f;
			waveFrequency = std::clamp(waveFrequency, 0.0f, 12.0f);
			if (!std::isfinite(wavePhase)) wavePhase = 0.0f;
			wavePhase = std::clamp(wavePhase, -12.0f, 12.0f);
			if (!std::isfinite(thicknessWave)) thicknessWave = 0.0f;
			thicknessWave = std::clamp(thicknessWave, -0.95f, 0.95f);
			if (!std::isfinite(thicknessWaveFrequency)) thicknessWaveFrequency = 2.6f;
			thicknessWaveFrequency = std::clamp(thicknessWaveFrequency, 0.0f, 12.0f);
			if (!std::isfinite(thicknessWavePhase)) thicknessWavePhase = 0.0f;
			thicknessWavePhase = std::clamp(thicknessWavePhase, -12.0f, 12.0f);
			if (!std::isfinite(thicknessLeft)) thicknessLeft = 1.45f;
			thicknessLeft = std::clamp(thicknessLeft, 0.0f, 8.0f);
			if (!std::isfinite(thicknessRight)) thicknessRight = 0.35f;
			thicknessRight = std::clamp(thicknessRight, 0.0f, 8.0f);
			if (!std::isfinite(thicknessPower)) thicknessPower = 1.35f;
			thicknessPower = std::clamp(thicknessPower, 0.05f, 8.0f);
			if (!std::isfinite(waistPosition)) waistPosition = 0.62f;
			waistPosition = std::clamp(waistPosition, 0.0f, 1.0f);
			if (!std::isfinite(waistDepth)) waistDepth = 0.22f;
			waistDepth = std::clamp(waistDepth, 0.0f, 0.95f);
			if (!std::isfinite(waistWidth)) waistWidth = 0.16f;
			waistWidth = std::clamp(waistWidth, 0.01f, 2.0f);
			if (!std::isfinite(thicknessAnchor)) thicknessAnchor = 0.0f;
			thicknessAnchor = std::clamp(thicknessAnchor, -1.0f, 1.0f);
			if (!std::isfinite(warpAnchorY)) warpAnchorY = 250.0f;
			warpAnchorY = std::clamp(warpAnchorY, -8000.0f, 8000.0f);
			if (!std::isfinite(rotationScale)) rotationScale = 1.0f;
			rotationScale = std::clamp(rotationScale, -4.0f, 4.0f);
			sliceCount = std::clamp(sliceCount, 1, 128);
			if (!std::isfinite(textSlicePixels)) textSlicePixels = 8.0f;
			textSlicePixels = std::clamp(textSlicePixels, 1.0f, 200.0f);
			textSliceMax = std::clamp(textSliceMax, 1, 64);
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
	};
}

void Register_cmp_CurvedUi2D(HotReload::HostContext& host, HotReload::SceneContext& scene);
