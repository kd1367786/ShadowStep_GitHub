#pragma once

#include <cstdint>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// ステージの床に生える、直立した長い草むら（生い茂った草原）。
	//
	// 草むらの形は glTF モデル（Asset/Model/MyGame/環境/Grass/GrassClump.gltf、Docs/Tools/make_grass_clump_gltf.py で生成）。
	// モデル内のメッシュ1つが草むら1種類で、床に何千個もランダムな向き・高さで並べる。
	//
	// このECSオブジェクトの位置を中心にした箱（横 areaHalfX × areaHalfZ、縦 scanUp / scanDown）の中を
	// 上から物理のレイで調べ、上向きの床（Ground / Default / Bump）にだけ草むらを立てる。
	// 床が無い所・壁の中・天井が低すぎる所には生えない。
	//
	// 揺れは2種類。
	//   風        : 草のメッシュは静的に作っておき、頂点シェーダーの草専用の風（モード5）で揺らす。
	//               突風の帯が風下へ流れ、来た所だけ大きくなびく。葉は弧を描いて倒れる（伸びない）。
	//               NodeGraph の「全体の風」（突風）にも反応する。
	//   プレイヤー : プレイヤーの近くの草だけCPUで曲げ直し、押しのけて倒す。走ると進む向きへ引きずられ、
	//               通り過ぎた後はばねのように少し揺れながらゆっくり起き上がる。
	//
	// 動く足場の上には生やさない前提（配置は読み込み時に一度だけ調べる）。
	struct cmp_GrassField final : public IComponent
	{
		bool enabled = true;

		// ---- 生やす範囲 ----
		float areaHalfX = 40.0f;   // 横の半分（m）
		float areaHalfZ = 40.0f;
		float scanUp = 40.0f;      // このオブジェクトの高さから上へ調べる距離（m）
		float scanDown = 40.0f;    // 下へ調べる距離（m）
		float density = 9.0f;      // 1㎡あたりの草むらの数（草むら1つ = 葉6〜9本）
		int maxBlades = 32000;     // 草むらの数の上限
		float minGroundNormalY = 0.82f; // これより傾いた面には生やさない（1=水平のみ）
		bool groundOnlyType = false;    // true: CollisionType::Ground の床だけ（Default / Bump の箱には生やさない）
		// true: 土台（範囲の中で一番広く床として当たったコライダー＝ステージの地面）にだけ生やす。
		// 壁・柱・飾りの上面には生やさない。床が数枚に分かれている時は、一番広い床の 30% 以上の広さがある床も含める。
		bool mainSurfaceOnly = true;
		int seed = 1;

		// ---- 見た目 ----
		float bladeHeight = 0.75f;        // 草むらの平均の高さ（m）
		float bladeHeightJitter = 0.35f;  // 高さのばらつき（0..1）
		float bladeWidth = 0.022f;        // 葉の根元の幅（m）。草むらの広がりも同じ割合で変わる。
		float bladeLean = 0.05f;          // 草むら全体の傾き（ラジアン）。まっすぐ直立させるため小さく。
		DirectX::XMFLOAT3 rootColor{ 0.05f, 0.13f, 0.03f };
		DirectX::XMFLOAT3 tipColor{ 0.40f, 0.66f, 0.19f };
		float colorJitter = 0.16f;
		bool castShadow = false;          // 影はゲームの「影の中」判定と見た目に影響するので既定はOFF
		float drawDistance = 60.0f;       // カメラからこれより遠い区画は描かない（m）
		// 遠くの間引き（連続LOD）。この距離までは全部の草むらを描き、それより遠くは画面上の密度が
		// おおよそ一定になるよう (距離/この値)^2 に1つだけ残して、残した草むらを太らせる。0 = 密度から自動。
		float lodDistance = 0.0f;
		float lodMinKeep = 1.0f;          // 遠くで残す草むらの割合の下限（1 = 間引かない）

		// ---- 風 ----
		float windStrength = 1.0f;
		float windSpeed = 1.8f;           // 揺れの速さ
		float windWaveScale = 0.45f;      // 突風の帯の細かさ（rad/m。0.45 で帯の間隔が約14m）
		float windGust = 1.0f;            // 突風の帯の強さ（0で一様なそよ風だけ）
		float windDirectionDeg = 35.0f;   // 風の向き（Y軸まわり、度）
		bool reactToGlobalWind = true;    // NodeGraph の「全体の風」（突風）に反応する
		bool timeReact = true;            // 時間停止で止まり、巻き戻しで逆に揺れる

		// ---- プレイヤー ----
		bool playerInteraction = true;
		float interactionRadius = 0.9f;   // 押しのける範囲（m）
		float pushStrength = 1.0f;        // 倒れる強さ
		float dragStrength = 1.0f;        // 走った向きへ引きずられる強さ
		float recoverSpeed = 1.0f;        // 起き上がる速さ

		// ---- Runtime only（保存しない） ----
		bool requestRebuild = false;
		int debugBladeCount = 0;
		int debugChunkCount = 0;
		int debugActiveChunks = 0;
		float debugScanProgress = 0.0f;
		std::string debugStatus;

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;
	};
}

using cmp_GrassField = ECS::cmp_GrassField;

// 草の配置・メッシュを作っている途中か（開始演出のカメラが、草が出そろうまで最初の視点で待つのに使う）。
// 草のSystemが動いていない（草の無いシーン）なら false。
namespace GrassLoadState
{
	bool IsLoading();
}

void Register_cmp_GrassField(HotReload::HostContext& host, HotReload::SceneContext& scene);
