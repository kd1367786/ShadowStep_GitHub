// 1回の描画で時計を2つまで描く。定数バッファは1フレーム1枠なので、
// 木ごとにDrawを分けると最後の値で全部上書きされてしまうため、まとめて渡す。
//   g[k*4+0] : 中心x, 中心y（画面左上原点のpx）, 半径px, 不透明度
//   g[k*4+1] : 今の時刻(0-1), 弧の始まり(0-1), 弧の長さ(0-1), 時期 + 8 * 宝石の時期
//              時期 0=成長中 / 1=満開（枯れない木の超過分）/ 2=満開（枯れるまで）/ 3=枯れ木（枯れてからの超過分）
//              宝石の時期 = 宝石の時刻をまたいだ先の時期。宝石はその時期の色で光る。
//   g[k*4+2] : 変化点の印×3（0-1, 無ければ-1）, 日数（1以上で下にバッジ、色も日数で変わる）
//   g[k*4+3] : 巻き戻しで前の姿へ戻る時刻(0-1, 無ければ-1), そこから今までの長さ(0-1), 戻った先の時期
//   g[9]     : 画面幅, 画面高さ, 時計の数, 経過秒（変化直前の脈打ち用）
//   g[10]    : 時間の流れ（-1=巻き戻し中 / 1=早送り中 / 0=それ以外）

cbuffer cbHotReloadFullscreen : register(b0)
{
	float4 g[11];
};

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float TAU = 6.2831853f;

// 日数で色を変える。0日 / 1日 / 2日 / 3日以上。[i*2]が弧の根元、[i*2+1]が先。
static const float3 kGrowPalette[8] =
{
	float3(0.30f, 0.85f, 0.62f), float3(0.72f, 1.00f, 0.55f),   // 若葉
	float3(0.20f, 0.78f, 0.90f), float3(0.55f, 0.98f, 1.00f),   // 水色
	float3(0.28f, 0.52f, 1.00f), float3(0.60f, 0.80f, 1.00f),   // 青
	float3(0.55f, 0.40f, 1.00f), float3(0.82f, 0.70f, 1.00f),   // すみれ
};
static const float3 kOverPalette[8] =
{
	float3(1.00f, 0.66f, 0.18f), float3(1.00f, 0.90f, 0.50f),   // 金
	float3(1.00f, 0.48f, 0.14f), float3(1.00f, 0.76f, 0.42f),   // 橙
	float3(1.00f, 0.34f, 0.30f), float3(1.00f, 0.66f, 0.56f),   // 珊瑚
	float3(0.95f, 0.25f, 0.55f), float3(1.00f, 0.60f, 0.80f),   // 赤紫
};

// 枯れ木（枯れ葉の茶）。成長・満開と同じく日数で4段階。
static const float3 kWitheredPalette[8] =
{
	float3(0.70f, 0.42f, 0.18f), float3(0.95f, 0.66f, 0.34f),   // 茶
	float3(0.60f, 0.34f, 0.16f), float3(0.86f, 0.56f, 0.30f),   // 焦げ茶
	float3(0.52f, 0.30f, 0.20f), float3(0.78f, 0.50f, 0.34f),   // 栗
	float3(0.44f, 0.26f, 0.22f), float3(0.70f, 0.46f, 0.38f),   // 小豆
};

// 時期ごとの色。成長=若葉系 / 満開=金系 / 枯れ木=茶系。k=0 が弧の根元、k=1 が先。
float3 PhaseColor(int phase, int pal, int k)
{
	int i = pal * 2 + k;
	float3 c = kWitheredPalette[i];
	if (phase == 0) c = kGrowPalette[i];
	else if (phase == 1 || phase == 2) c = kOverPalette[i];
	return c;
}

// ---- 時期のアイコン（紋章の中に描く）。p は紋章の中心から、s は紋章の半径。距離を返す。 ----
float SegDist(float2 p, float2 a, float2 b)
{
	float2 pa = p - a;
	float2 ba = b - a;
	float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6f));
	return length(pa - ba * h);
}

float2 Rot(float2 p, float angle)
{
	float c = cos(angle);
	float s = sin(angle);
	return float2(c * p.x + s * p.y, -s * p.x + c * p.y);
}

// 葉の形（2つの円の交わり）。長さ方向が x。
float LensDist(float2 p, float halfLen, float halfWid)
{
	float r = (halfLen * halfLen + halfWid * halfWid) / (2.0f * halfWid);
	float o = r - halfWid;
	return max(length(p - float2(0.0f, o)) - r, length(p + float2(0.0f, o)) - r);
}

// 芽: 茎と、左右に大きく開いた双葉。小さく描いても「芽」と分かるよう葉を太めにする。
float IconSprout(float2 p, float s)
{
	float stem = SegDist(p, float2(0.0f, 0.62f * s), float2(0.0f, -0.02f * s)) - 0.085f * s;
	float left = LensDist(Rot(p - float2(-0.34f * s, -0.16f * s), 0.45f), 0.40f * s, 0.21f * s);
	float right = LensDist(Rot(p - float2(0.36f * s, -0.30f * s), -0.55f), 0.44f * s, 0.23f * s);
	return min(stem, min(left, right));
}

// 満開: 丸い樹冠と幹。
float IconCrown(float2 p, float s)
{
	float trunk = SegDist(p, float2(0.0f, 0.58f * s), float2(0.0f, 0.10f * s)) - 0.08f * s;
	float c0 = length(p - float2(0.0f, -0.20f * s)) - 0.38f * s;
	float c1 = length(p - float2(-0.30f * s, 0.02f * s)) - 0.26f * s;
	float c2 = length(p - float2(0.30f * s, 0.02f * s)) - 0.26f * s;
	return min(trunk, min(c0, min(c1, c2)));
}

// 枯れ木: 葉の無い枝。
float IconBareTwig(float2 p, float s)
{
	float w = 0.065f * s;
	float d = SegDist(p, float2(0.0f, 0.60f * s), float2(0.0f, -0.05f * s)) - w;
	d = min(d, SegDist(p, float2(0.0f, 0.10f * s), float2(-0.40f * s, -0.42f * s)) - w * 0.85f);
	d = min(d, SegDist(p, float2(0.0f, -0.05f * s), float2(0.34f * s, -0.52f * s)) - w * 0.85f);
	d = min(d, SegDist(p, float2(0.18f * s, -0.30f * s), float2(0.46f * s, -0.26f * s)) - w * 0.6f);
	d = min(d, SegDist(p, float2(-0.22f * s, -0.18f * s), float2(-0.46f * s, -0.12f * s)) - w * 0.6f);
	return d;
}

float IconDistance(int phase, float2 p, float s)
{
	if (phase == 0) return IconSprout(p, s);
	if (phase == 1 || phase == 2) return IconCrown(p, s);
	return IconBareTwig(p, s);
}

// 7セグの数字。bit: a b c d e f g, 7=中央縦上, 8=中央縦下（「1」を真ん中に置く用）
static const uint kDigitMask[10] = { 63u, 384u, 91u, 79u, 102u, 109u, 125u, 7u, 127u, 111u };
static const float4 kDigitSeg[9] =
{
	float4(-0.14f, -0.24f,  0.14f, -0.24f),  // a
	float4( 0.14f, -0.24f,  0.14f,  0.00f),  // b
	float4( 0.14f,  0.00f,  0.14f,  0.24f),  // c
	float4(-0.14f,  0.24f,  0.14f,  0.24f),  // d
	float4(-0.14f,  0.00f, -0.14f,  0.24f),  // e
	float4(-0.14f, -0.24f, -0.14f,  0.00f),  // f
	float4(-0.14f,  0.00f,  0.14f,  0.00f),  // g
	float4( 0.00f, -0.24f,  0.00f,  0.00f),  // 中央縦上
	float4( 0.00f,  0.00f,  0.00f,  0.24f),  // 中央縦下
};

float4 Over(float4 dst, float3 rgb, float a)
{
	a = saturate(a);
	float outA = a + dst.a * (1.0f - a);
	float3 c = (rgb * a + dst.rgb * dst.a * (1.0f - a)) / max(outA, 1e-5f);
	return float4(c, outA);
}

// d < 0 が内側の距離から、ふちを1pxぼかした塗り。
float Fill(float d, float aa)
{
	return saturate(0.5f - d / aa);
}

float2 Dir(float a01)
{
	return float2(sin(a01 * TAU), -cos(a01 * TAU));
}

float Diamond(float2 p)
{
	float2 q = abs(p);
	return q.x + q.y;
}

float Segment(float2 p, float2 a, float2 b)
{
	float2 pa = p - a;
	float2 ba = b - a;
	float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6f));
	return length(pa - ba * h);
}

float RoundBox(float2 p, float2 halfSize, float radius)
{
	float2 q = abs(p) - halfSize + radius;
	return min(max(q.x, q.y), 0.0f) + length(max(q, 0.0f)) - radius;
}

float DigitDistance(float2 p, uint n)
{
	uint mask = kDigitMask[min(n, 9u)];
	float dmin = 9.0f;
	[unroll]
	for (uint i = 0; i < 9; ++i)
	{
		if ((mask & (1u << i)) == 0u) continue;
		float2 a = kDigitSeg[i].xy;
		float2 b = kDigitSeg[i].zw;
		// 継ぎ目が重ならないよう少し縮める
		float2 m = (a + b) * 0.5f;
		dmin = min(dmin, Segment(p, m + (a - m) * 0.78f, m + (b - m) * 0.78f));
	}
	return dmin;
}

// 輪の上の弧（両端が丸い帯）までの距離。u は弧の始まり0〜終わり1。
float ArcDist(float2 d, float r, float ang, float start, float len, float rm, out float u)
{
	float rel = frac(ang - start + 1.0f);
	if (len >= 0.999f)
	{
		u = rel;
		return abs(r - rm);
	}
	float d0 = length(d - Dir(start) * rm);
	float d1 = length(d - Dir(start + len) * rm);
	bool inside = rel <= len;
	u = inside ? rel / max(len, 1e-4f) : (d1 < d0 ? 1.0f : 0.0f);
	return inside ? abs(r - rm) : min(d0, d1);
}

float4 Clock(float2 px, float4 A, float4 B, float4 C, float4 D, float flowDir, float time)
{
	float R = A.z;
	if (R <= 0.0f || A.w <= 0.001f) return 0;

	float2 d = (px - A.xy) / R;
	float r = length(d);
	// 紋章（右上）・日数のバッジ（下）の外は描かない。
	float2 emblemCenter = float2(0.74f, -0.74f);
	bool nearEmblem = length(d - emblemCenter) < 0.50f;
	if (!nearEmblem && r > 1.25f && (abs(d.x) > 1.3f || d.y < 0.0f || d.y > 1.95f)) return 0;

	float aa = 1.5f / R;
	// 0時が真上、時計回り（画面はy下向き）。
	float ang = frac(atan2(d.x, -d.y) / TAU + 1.0f);
	uint packed = (uint)max(round(B.w), 0.0f);
	int phase = clamp((int)(packed % 8u), 0, 3);
	int gemPhase = clamp((int)(packed / 8u), 0, 3);
	// 超過分（満開後 / 枯れた後）は弧の向きが逆。宝石は弧の始まり（ここまで戻すと前の姿へ）。
	bool overflow = phase == 1 || phase == 3;
	int days = (int)C.w;
	int pal = min(days, 3);
	float3 cA = PhaseColor(phase, pal, 0);
	float3 cB = PhaseColor(phase, pal, 1);
	// 宝石は「またいだ先の姿」の色。満開の木なら、枯れる直前は宝石だけ茶色に光る。
	float3 gemColor = PhaseColor(gemPhase, 0, 1);

	// 巻き戻し中は「戻る側」（直前の変化点 / 超過分の始まり）を強調し、進む側の弧を沈める。
	bool rewinding = flowDir < -0.5f;
	float backMark = D.x;
	float backLen = D.y;
	bool hasBack = !overflow && backMark >= 0.0f;
	float3 backColor = PhaseColor(clamp((int)round(D.z), 0, 3), 0, 1);
	float fwdDim = rewinding && !overflow ? 0.45f : 1.0f;

	float4 col = 0;

	// 落ち影
	float sd = length(d - float2(0.0f, 0.07f));
	col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.38f * saturate((1.14f - sd) / 0.24f));

	// 文字盤
	float face = Fill(r - 0.80f, aa);
	col = Over(col, lerp(float3(0.12f, 0.15f, 0.20f), float3(0.04f, 0.05f, 0.08f), saturate(r / 0.80f)), 0.74f * face);

	// 弧の範囲。u は弧の始まり0〜終わり1。
	float start = B.y;
	float len = B.z;
	float rel = frac(ang - start + 1.0f);
	bool fullRing = len >= 0.999f;

	// 残り時間（満開後は超過分）を扇形でも塗る。面で見えるので一目で量が分かる。
	if (len > 0.0005f)
	{
		float uPie = fullRing ? rel : rel / max(len, 1e-4f);
		float kPie = overflow ? 1.0f - uPie : uPie;
		float pieEdge = fullRing
			? 1.0f
			: saturate((len - rel) * TAU * r / aa + 0.5f) * saturate(rel * TAU * r / aa + 0.5f);
		col = Over(col, lerp(cA, cB, kPie), (0.16f + 0.22f * kPie) * pieEdge * Fill(r - 0.76f, aa) * fwdDim);
	}

	// つやと縁
	float sheen = length((d - float2(0.0f, -0.40f)) / float2(0.58f, 0.30f));
	col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.07f * saturate((1.0f - sheen) / 0.5f) * face);
	col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.22f * Fill(abs(r - 0.80f) - 0.008f, aa));

	// 目盛り: 24の小さな点、0/6/12/18時は短い棒
	float tickIdx = round(ang * 24.0f);
	float along = abs(frac(ang - tickIdx / 24.0f + 0.5f) - 0.5f) * TAU * r;
	bool major = fmod(tickIdx, 6.0f) < 0.5f;
	float minorDot = Fill(length(float2(along, r - 0.69f)) - 0.014f, aa);
	float majorBar = Fill(max(along - 0.016f, abs(r - 0.665f) - 0.045f), aa);
	col = Over(col, float3(1.0f, 1.0f, 1.0f), major ? 0.85f * majorBar : 0.28f * minorDot);

	// リングの溝と弧（両端が丸い帯）
	const float rm = 0.92f;
	const float hw = 0.07f;
	col = Over(col, float3(0.02f, 0.03f, 0.05f), 0.55f * Fill(abs(r - rm) - hw - 0.02f, aa));
	col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.10f * Fill(abs(r - rm) - hw, aa));

	// 戻る側の弧: 直前の変化点 → 今。細い帯で、変化点に近いほど濃い。
	// ここまで針を戻すと前の姿（戻った先の時期の色）へ戻る。巻き戻し中ははっきり出す。
	if (hasBack && backLen > 0.0005f)
	{
		float ub;
		float db = ArcDist(d, r, ang, backMark, backLen, rm, ub);
		float kb = 1.0f - ub;
		float bhw = hw * 0.55f;
		float backA = rewinding ? 0.95f : 0.40f;
		float outsideB = max(db - bhw, 0.0f);
		if (rewinding)
			col = Over(col, backColor, 0.30f * exp(-outsideB * outsideB / (2.0f * 0.07f * 0.07f)) * (0.4f + 0.6f * kb) * step(bhw, db));
		col = Over(col, backColor, backA * (0.45f + 0.55f * kb) * Fill(db - bhw, aa));
	}

	if (len > 0.0005f)
	{
		float u;
		float dist = ArcDist(d, r, ang, start, len, rm, u);
		// 成長中: 今（薄い）→ 変化する時刻（濃い）。超過中: 満開になった時刻（濃い）→ 今（薄い）。
		float k = overflow ? 1.0f - u : u;
		float3 arcCol = lerp(cA, cB, k);
		float outside = max(dist - hw, 0.0f);
		col = Over(col, arcCol, 0.32f * exp(-outside * outside / (2.0f * 0.08f * 0.08f)) * (0.4f + 0.6f * k) * step(hw, dist) * fwdDim);
		float band = Fill(dist - hw, aa);
		col = Over(col, arcCol, (0.60f + 0.40f * k) * band * fwdDim);
		col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.20f * band * saturate((r - rm) / hw) * fwdDim);
	}

	// この先の変化の時刻（◇）。先頭（C.x）は下の宝石で出す。
	[unroll]
	for (int m = 1; m < 3; ++m)
	{
		float mark = C[m];
		if (mark < 0.0f) continue;
		float dia = Diamond(d - Dir(mark) * rm);
		col = Over(col, float3(0.02f, 0.03f, 0.05f), 0.7f * Fill(dia - 0.12f, aa));
		col = Over(col, float3(0.95f, 0.97f, 0.95f), Fill(dia - 0.08f, aa));
	}

	// 変化する時刻の宝石。成長中は弧の先、超過中は弧の始まり（ここまで戻すと縮み始める）。
	// 変化まで1時間を切ったら脈打つ。
	// 変化まで1時間を切ったら脈打つ。進む向き（巻き戻し中以外）は弧の先、
	// 巻き戻し中は戻る側（超過分の始まり / 直前の変化点の輪）までの残りで見る。
	float tipA = overflow ? start : start + len;
	bool soonFwd = !rewinding && !overflow && days == 0 && len * 24.0f < 1.0f;
	bool soonBackOverflow = rewinding && overflow && days == 0 && len * 24.0f < 1.0f;
	bool soonBackRing = rewinding && hasBack && backLen * 24.0f < 1.0f;
	bool soon = soonFwd || soonBackOverflow || soonBackRing;
	float pulseWave = 0.5f + 0.5f * sin(time * 6.0f);
	float pulse = (soonFwd || soonBackOverflow) ? pulseWave : 0.0f;
	float td = length(d - Dir(tipA) * rm);
	float glowR = 0.13f + 0.06f * pulse;
	float gemDim = overflow ? 1.0f : fwdDim;
	col = Over(col, gemColor, (0.50f + 0.35f * pulse) * exp(-td * td / (2.0f * glowR * glowR)) * gemDim);
	col = Over(col, float3(0.02f, 0.03f, 0.05f), 0.6f * Fill(td - 0.12f, aa) * gemDim);
	col = Over(col, gemColor, Fill(td - 0.10f, aa) * gemDim);
	col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.95f * Fill(td - 0.045f, aa) * gemDim);

	// 戻る時刻の輪（中が空いた輪 = 「戻すとここで前の姿へ」）。進む宝石（塗りつぶし）と見分けられる形にする。
	if (hasBack)
	{
		float bpulse = soonBackRing ? pulseWave : 0.0f;
		float bd = length(d - Dir(backMark) * rm);
		float ringR = 0.085f + 0.02f * bpulse;
		float ringA = rewinding ? 1.0f : 0.70f;
		if (rewinding)
		{
			float bgR = 0.12f + 0.06f * bpulse;
			col = Over(col, backColor, (0.40f + 0.40f * bpulse) * exp(-bd * bd / (2.0f * bgR * bgR)));
		}
		col = Over(col, float3(0.02f, 0.03f, 0.05f), 0.65f * ringA * Fill(bd - ringR - 0.035f, aa));
		col = Over(col, backColor, ringA * Fill(abs(bd - ringR) - 0.024f, aa));
		col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.85f * ringA * Fill(bd - 0.028f, aa));
	}

	// 今の時刻の針（根元が太く、先が細い）と影
	float2 hd = Dir(B.x);
	float t = dot(d, hd);
	float span = saturate(t / aa + 0.5f + 0.12f / aa) * saturate((0.62f - t) / aa + 0.5f);
	float width = 0.045f - 0.030f * saturate(t / 0.62f);
	float2 ds = d - float2(0.0f, 0.03f);
	float ts = dot(ds, hd);
	col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.35f * Fill(length(ds - hd * ts) - width - 0.01f, aa) * span);
	col = Over(col, float3(1.0f, 0.97f, 0.92f), Fill(length(d - hd * t) - width, aa) * span);
	col = Over(col, cB, Fill(r - 0.08f, aa));
	col = Over(col, float3(0.05f, 0.06f, 0.09f), Fill(r - 0.035f, aa));

	// 日数のバッジ（1日以上の時だけ）: 太陽のアイコン + 大きな数字
	if (days >= 1)
	{
		uint n = (uint)min(days, 99);
		uint digitCount = n >= 10u ? 2u : 1u;
		float halfW = 0.36f + 0.19f * (float)digitCount;
		const float hh = 0.30f;
		float2 p = d - float2(0.0f, 1.46f);
		float body = RoundBox(p, float2(halfW, hh), hh);
		col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.35f * saturate((0.10f - RoundBox(p - float2(0.0f, 0.06f), float2(halfW, hh), hh)) / 0.14f));
		col = Over(col, lerp(cA * 0.62f, cA * 0.36f, saturate((p.y + hh) / (2.0f * hh))), 0.96f * Fill(body, aa));
		col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.10f * Fill(body, aa) * saturate(-p.y / hh));
		col = Over(col, cB, 0.95f * Fill(abs(body) - 0.02f, aa));

		// 太陽（円 + 8本の光）
		float2 ip = p - float2(-halfW + 0.30f, 0.0f);
		float ir = length(ip);
		float ia = frac(atan2(ip.x, -ip.y) / TAU + 1.0f);
		float rayIdx = round(ia * 8.0f);
		float rayAlong = abs(frac(ia - rayIdx / 8.0f + 0.5f) - 0.5f) * TAU * ir;
		float sun = min(ir - 0.095f, max(rayAlong - 0.022f, abs(ir - 0.175f) - 0.045f));
		col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.35f * Fill(sun - 0.03f, aa));
		col = Over(col, float3(1.0f, 0.95f, 0.75f), Fill(sun, aa));

		// 数字
		uint tens = n / 10u;
		uint ones = n % 10u;
		[unroll]
		for (uint i = 0; i < 2; ++i)
		{
			if (i >= digitCount) continue;
			uint value = (digitCount == 2u && i == 0u) ? tens : ones;
			float dd = DigitDistance(p - float2(-halfW + 0.72f + 0.36f * (float)i, 0.0f), value);
			col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.45f * Fill(dd - 0.075f, aa));
			col = Over(col, float3(1.0f, 1.0f, 1.0f), Fill(dd - 0.05f, aa));
		}
	}

	// 時期の紋章（右上）。どの時期も同じ場所・同じ形の丸で、中の絵と色だけが変わる。
	//   芽（成長中）/ 樹冠（満開）/ 枝（枯れ木）
	// 次の変化まで1時間を切ると、宝石と一緒に縁が脈打つ。
	{
		const float er = 0.33f;
		float2 ep = d - emblemCenter;
		float ed = length(ep) - er;
		float epulse = soon ? pulseWave : 0.0f;
		col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.40f * saturate((0.08f - (length(ep - float2(0.0f, 0.05f)) - er)) / 0.12f));
		col = Over(col, lerp(float3(0.13f, 0.16f, 0.21f), float3(0.05f, 0.06f, 0.09f), saturate((ep.y + er) / (2.0f * er))), 0.96f * Fill(ed, aa));
		col = Over(col, cB, (0.85f + 0.15f * epulse) * Fill(abs(ed + 0.018f) - 0.022f - 0.012f * epulse, aa));
		const float iconScale = er * 0.80f;
		float icon = IconDistance(phase, ep, iconScale);
		col = Over(col, float3(0.0f, 0.0f, 0.0f), 0.45f * Fill(icon - 0.03f, aa) * Fill(ed, aa));
		col = Over(col, lerp(cA, cB, 0.65f), Fill(icon, aa) * Fill(ed, aa));
		col = Over(col, float3(1.0f, 1.0f, 1.0f), 0.10f * Fill(ed, aa) * saturate(-ep.y / er));
	}

	col.a *= A.w;
	return col;
}

float4 main(PSInput i) : SV_TARGET
{
	float2 px = i.UV * g[9].xy;
	int count = (int)g[9].z;
	float time = g[9].w;
	float flowDir = g[10].x;
	float4 col = 0;
	[unroll]
	for (int k = 0; k < 2; ++k)
	{
		if (k < count)
		{
			float4 c = Clock(px, g[k * 4 + 0], g[k * 4 + 1], g[k * 4 + 2], g[k * 4 + 3], flowDir, time);
			col = Over(col, c.rgb, c.a);
		}
	}
	if (col.a <= 0.001f) discard;
	return col;
}
