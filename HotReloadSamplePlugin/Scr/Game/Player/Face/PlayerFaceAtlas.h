#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <DirectXMath.h>

#include "Framework/Graphics/Geometry/Model.h"

// ゴースト（Gost2.gltf）の表情の並びと、顔パーツへの当て方。
//
// 顔はモデルの「顔パーツ」（別マテリアルの薄い板）に貼った表情アトラス PlayerFace_Atlas.png（4x4）で描いている。
// 顔パーツの UV は左上のセル（通常顔）だけを指すので、Material の UV 範囲の offset をセルの位置へずらすだけで
// 表情が切り替わる（テクスチャの読み直しなし）。
// モデルと画像は Asset/Model/MyGame/キャラクター/ダウンロードアセット/gost/make_player_face.py で作る。
//
// ステージのプレイヤー（sys_PlayerFace / sys_PlayerEmote）と、ステージセレクトのゴースト（sys_PersonaBackdrop）が使う。
// 顔に描くのは目・まぶた・眉・口・ほっぺだけ。汗・怒りマーク・Z・鼻ちょうちん・キラキラは 2D エフェクト
// （PersonaGhostFxShader の粒）で、顔の付け所（kNoseUv / kTempleUv）から出す。
//
// 並びはアトラスのセル番号と同じ（左上から右へ、行ごと）。
enum class PlayerFaceExpression : int
{
	Normal = 0,    // いつもの顔（まるい目とにっこり口）
	Blink,         // まばたき
	Happy,         // 笑顔（クリア・鍵を使った・チェックポイント）
	Excited,       // わくわく（ジャンプの上り・鍵を拾った）
	Land,          // ぎゅっ（着地・壁にぶつかった・押された）
	Worried,       // 焦り（日向・影の端・夜が近い）
	Pain,          // 苦しい・こらえる（日向で消えかけ・夜の闇）
	Dead,          // ぐるぐる目（ゲームオーバー・目が回った）
	Surprised,     // びっくり（長い落下・つつかれた）
	Relaxed,       // 目を閉じてほっこり（滑空・放置・影に戻ってほっとした）
	Angry,         // ぷんぷん（つつかれすぎ・ノードから）
	Sad,           // 悲しい（ノードから）
	Bliss,         // うっとり（なでられている）
	Love,          // ハートの目（なでて喜びが溜まった）
	Sleepy,        // ねむい（うとうと）
	Sleep,         // すやすや（Z・鼻ちょうちんは 2D エフェクトで別に出す）
	Count
};

const char* PlayerFaceExpressionToString(PlayerFaceExpression e);
// Inspector・ノードのコンボ用の表示名（日本語）。
const char* PlayerFaceExpressionLabel(PlayerFaceExpression e);

namespace PlayerFaceAtlas
{
	constexpr int kColumns = 4;
	constexpr int kRows = 4;

	// 顔パーツの UV（左上のセル = 通常顔の範囲 0..0.25）での、2D エフェクトの付け所。
	// make_player_face.py の顔の配置（目・口の位置と ZOOM）から決めた値。
	//   鼻      : 目と口の間（鼻ちょうちんの付け根）
	//   こめかみ: 正面から見て右の目の外側・上（Z・汗・怒りマークの出どころ）
	inline constexpr DirectX::XMFLOAT2 kNoseUv{ 0.125f, 0.145f };
	inline constexpr DirectX::XMFLOAT2 kTempleUv{ 0.219f, 0.068f };

	// 顔パーツの番号を決める。-1 なら最後のパーツ（make_player_face.py は顔を最後へ足す）。
	// 顔パーツが無いモデル（パーツが1つ）なら -1 を返す（体へ当ててしまわないように）。
	inline int ResolveFacePart(const ModelData& data, int requested)
	{
		const int count = static_cast<int>(data.GetMeshParts().size());
		if (requested >= 0) return requested < count ? requested : -1;
		return count >= 2 ? count - 1 : -1;
	}

	// 顔パーツの中で、指定の UV に一番近い頂点を探す（鼻・こめかみなど、エフェクトの付け所）。無ければ -1。
	inline int FindFaceVertex(const ModelData& data, int part, const DirectX::XMFLOAT2& uv)
	{
		const auto& parts = data.GetMeshParts();
		if (part < 0 || part >= static_cast<int>(parts.size())) return -1;
		const auto& verts = parts[static_cast<size_t>(part)].mesh.GetCpuVertices();
		int best = -1;
		float bestD = 1.0e9f;
		for (size_t i = 0; i < verts.size(); ++i)
		{
			const float dx = verts[i].texcoord.x - uv.x;
			const float dy = verts[i].texcoord.y - uv.y;
			const float d = dx * dx + dy * dy;
			if (d < bestD) { bestD = d; best = static_cast<int>(i); }
		}
		return best;
	}

	// 顔パーツの UV offset をセルの左上へ、倍率は 1 のまま（顔パーツの UV が左上のセルだけを指しているため）。
	inline bool ApplyCell(ModelData& data, int part, int cell, int columns = kColumns, int rows = kRows)
	{
		auto& parts = data.GetMeshPartsMutable();
		if (part < 0 || part >= static_cast<int>(parts.size())) return false;
		columns = std::max(columns, 1);
		rows = std::max(rows, 1);
		if (cell < 0 || cell >= columns * rows) cell = 0;
		const float cw = 1.0f / static_cast<float>(columns);
		const float ch = 1.0f / static_cast<float>(rows);
		const DirectX::XMFLOAT2 minUv{ static_cast<float>(cell % columns) * cw, static_cast<float>(cell / columns) * ch };
		const DirectX::XMFLOAT2 maxUv{ minUv.x + 1.0f, minUv.y + 1.0f };
		parts[static_cast<size_t>(part)].material.SetTextureUvRegion(minUv, maxUv);
		return true;
	}

	// まばたきの時計。Tick が true の間は目を閉じて見せる。
	struct Blinker
	{
		float intervalMin = 2.2f;
		float intervalMax = 5.5f;
		float closedSeconds = 0.12f;
		float doubleChance = 0.2f;

		float timer = 2.5f;
		float remaining = 0.0f;
		bool queued = false;
		uint32_t random = 0x6C8E9CF5u;

		float Random01()
		{
			uint32_t x = random ? random : 0x9E3779B9u;
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			random = x;
			return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
		}

		bool Tick(float dt)
		{
			if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
			if (remaining > 0.0f)
			{
				remaining -= dt;
				if (remaining <= 0.0f)
				{
					remaining = 0.0f;
					timer = queued ? closedSeconds * 1.2f : intervalMin + (intervalMax - intervalMin) * Random01();
					queued = false;
				}
				return remaining > 0.0f;
			}
			timer -= dt;
			if (timer <= 0.0f)
			{
				remaining = closedSeconds;
				if (!queued && Random01() < doubleChance) queued = true;
				return true;
			}
			return false;
		}
	};
}
