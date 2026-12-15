#pragma once

#include "Pch.h"

#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"
#include "Framework/Shader/PostProcessShader/PostProcessShader.h"

class Texture;

namespace HRShader
{
	// ステージセレクトの水晶玉。
	//
	// 球メッシュのUVへステージ画像を巻き付けると、画像の端が球の裏へ回り込み、
	// 正面には画像の一部しか来ない上に魚眼のように歪む。ポリゴンの角も輪郭に出る。
	// ここでは画面の各ピクセルからカメラのレイを飛ばして球と交差させ、
	//   ・中身   … 球の中心を通りカメラへ向いた板にステージ画像を立てて、屈折したレイで覗く
	//              （中央は正立で少し拡大、縁へ行くほど景色が寄ってガラスの厚みになる）
	//   ・縁     … 暗いガラスの帯に、全反射で映る逆さまの小さな景色
	//   ・表面   … 暗い撮影スタジオ（キー・ストリップ・縁取り光）の映り込みとフレネル
	//   ・内部光 … 縁の内側に溜まる集光、浮遊するきらめき
	// を1パスで描く。輪郭は解析的な球なので、どれだけ寄っても角が出ない。
	//
	// Sprite2Dパスの中で、シーンに置いたドームの水晶パーツの真上へ重ねて描く。
	// 交差を厳密に解くので、メッシュの水晶とぴったり同じ位置・大きさになる。
	class StageCrystalShader final
	{
	public:
		struct Params
		{
			// ---- カメラ（ワールド空間） ----
			DirectX::XMFLOAT3 cameraPosition{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 cameraRight{ 1.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 cameraUp{ 0.0f, 1.0f, 0.0f };
			DirectX::XMFLOAT3 cameraForward{ 0.0f, 0.0f, 1.0f };
			// 画角の半分のtan。投影行列の _11 / _22 の逆数。
			float tanHalfX = 0.577f;
			float tanHalfY = 0.577f;

			// ---- 球 ----
			DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
			float radius = 1.0f;

			float time = 0.0f;
			float opacity = 1.0f;
			// 選択中で1、隣へ1つずれると0。光り方と明るさに効く。
			float focus = 1.0f;
			// 未開放で1。曇りガラスのように中身をぼかして沈める。
			float locked = 0.0f;
			// 選択した瞬間に光の帯が斜めに走る。0..1で進み、0以下なら出さない。
			float sweep = 0.0f;
			// きらめきの配置をドームごとにずらす。
			float seed = 0.0f;

			// ---- 中身の画像 ----
			float imageAspect = 16.0f / 9.0f;
			// 1で「水晶の直径 = 画像の高さ」。大きいほど寄る。
			float imageZoom = 0.62f;
			// ミップの段。呼ぶ側が画面上の大きさから決める（細かい画像のちらつき防止）。
			float imageLod = 0.0f;
			float imageBrightness = 1.0f;
			// 屈折の効き。1で物理どおり（中央が少し拡大され、縁へ行くほど景色が寄る）、0で全く歪まない。
			float refraction = 1.0f;
			float chromatic = 0.02f;
			float ior = 1.30f;

			// ---- 表面と内部の光 ----
			float highlight = 1.0f;
			float envStrength = 1.0f;
			float caustic = 0.7f;
			float sparkle = 0.5f;
			float halo = 0.20f;
			// 縁の厚みの帯（暗いガラスと逆さまの小さな景色）の濃さ。
			float edgeDarken = 0.85f;
			// 中の景色の彩度とコントラストを上げる量。
			float vibrance = 0.5f;
			// 未開放時のぼかし（ミップの段を足す量）。
			float lockedBlurLod = 3.0f;
			// 2Dの後に掛かる最終の色調補正とACES。compensateTonemap=true なら逆算して打ち消し、
			// シェーダーで作った色がそのまま画面に出るようにする。
			bool compensateTonemap = true;
			// 画像がsRGBチャンク付きPNGで、読み込みで二重にリニア化されている時はtrue。
			bool imageDoubleDecoded = false;

			// ---- 台座 ----
			// 台座の上面（ワールド、Y上向きの水平面）。ここへ接地の影と集光を落とす。
			bool hasBase = false;
			DirectX::XMFLOAT3 baseCenter{ 0.0f, 0.0f, 0.0f };
			float baseRadius = 0.0f;
			float contactShadow = 0.55f;
			float baseCaustic = 0.35f;
			PostProcessShader::ColorGradingSettings grading{};

			DirectX::XMFLOAT4 glassColor{ 0.02f, 0.06f, 0.13f, 1.0f };
			DirectX::XMFLOAT4 glowColor{ 0.55f, 0.85f, 1.00f, 1.0f };
		};

		StageCrystalShader() = default;
		~StageCrystalShader() = default;

		bool EnsureReady();
		// texture はSRVを持つ必要がある。hasImage=false の時は texture をバインドするだけで読まず、
		// 中身を深いガラス色で描く（テクスチャ付きPSOはSRVが無いと描けないため、何か差しておく）。
		void Draw(const Params& params, const Texture& texture, bool hasImage);
		void Term();

		bool IsReady() const { return m_shader.IsReady(); }
		const std::string& GetLastError() const { return m_shader.GetLastError(); }

	private:
		FullscreenShader2D m_shader;
	};
}
