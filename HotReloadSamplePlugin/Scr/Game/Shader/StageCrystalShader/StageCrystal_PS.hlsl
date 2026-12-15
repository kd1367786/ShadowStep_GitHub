cbuffer cbHotReloadFullscreen : register(b0)
{
	float4 g_CamPos;     // xyz: カメラ位置           w: 時間
	float4 g_CamRight;   // xyz: 右 * tan(半画角X)    w: 画像の横縦比
	float4 g_CamUp;      // xyz: 上 * tan(半画角Y)    w: focus
	float4 g_CamFwd;     // xyz: 前                   w: 不透明度
	float4 g_Sphere;     // xyz: 中心                 w: 半径
	float4 g_GlassColor; // rgb: 深いガラス色         w: locked
	float4 g_GlowColor;  // rgb: 光の色               w: halo
	float4 g_Image;      // zoom, refraction, chromatic, brightness
	float4 g_Light;      // highlight, caustic, sparkle, seed
	float4 g_Misc;       // imageLod, envStrength, lockedBlurLod, sweep
	float4 g_Misc2;      // edgeDarken, vibrance, ior（負なら画像なし）, 二重デコードの戻し（1で有効）
	// 最終の色調補正（PostProcess_PS.hlsl の ApplyColorGradingLinear と同じ値）。逆算に使う。
	float4 g_Grade0;     // contrast, saturation, temperature, tint
	float4 g_Grade1;     // shadowLift, shadowThreshold, exposure, 有効なら1
	float4 g_GradeLift;
	float4 g_GradeGamma;
	float4 g_GradeGain;
	float4 g_Base;       // xyz: 台座上面の中心（ワールド）, w: 台座の半径（0なら無し）
	float4 g_BaseParam;  // x: 接地の影, y: 台座への集光
	float4 g_Reserved0;
};

Texture2D    g_Tex     : register(t0);
SamplerState g_Sampler : register(s0);

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

static const float kPi = 3.14159265f;

float Hash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// 2DはPostRTへ描かれ、その後で最終の露出とACESトーンマップを通る（Application の Sprite2D パス）。
// そのままだと中間調が持ち上がり、明るい所は潰れて、水晶全体が白っぽく浅くなる。
// 出したい色にACESの逆関数を掛けておき、トーンマップ後にちょうどその色が出るようにする。
float3 InverseACESFilm(float3 y)
{
	y = clamp(y, 0.0f, 0.985f);
	float3 A = 2.43f * y - 2.51f;
	float3 B = 0.59f * y - 0.03f;
	float3 Cc = 0.14f * y;
	return (-B - sqrt(max(B * B - 4.0f * A * Cc, 0.0f))) / (2.0f * A);
}

// PostProcess_PS.hlsl の main は
//   露出 → 暗部持ち上げ → 色温度 → lift/gamma/gain → 彩度 → コントラスト → ACES
// の順に掛ける。これを逆順にたどって、トーンマップ後にちょうど c が出る値を作る。
float3 CompensateTonemap(float3 c)
{
	if (g_Grade1.w < 0.5f) return c;

	float3 x = InverseACESFilm(c);

	float contrast = max(g_Grade0.x, 0.05f);
	x = max((x - 0.18f) / contrast + 0.18f, 0.0f);

	float saturation = max(g_Grade0.y, 0.05f);
	float l = Luma(x);
	x = max(l + (x - l) / saturation, 0.0f);

	x = x / max(g_GradeGain.rgb, 1.0e-3f);
	x = pow(max(x, 0.0f), max(g_GradeGamma.rgb, 0.05f));
	x = max(x - g_GradeLift.rgb, 0.0f);

	float temperature = clamp(g_Grade0.z, -1.0f, 1.0f);
	float tint = clamp(g_Grade0.w, -1.0f, 1.0f);
	float3 balance = float3(
		1.0f + temperature * 0.12f + max(tint, 0.0f) * 0.05f,
		1.0f + max(-tint, 0.0f) * 0.10f - max(tint, 0.0f) * 0.06f,
		1.0f - temperature * 0.12f + max(tint, 0.0f) * 0.05f);
	x = x / max(balance, 0.05f);

	// 暗部持ち上げは足し算なので、持ち上げ後の明るさで見積もった量を引く（1回の近似で十分合う）。
	float shadowLift = max(g_Grade1.x, 0.0f);
	if (shadowLift > 0.0001f)
	{
		float mask = 1.0f - smoothstep(0.0f, max(g_Grade1.y, 0.0001f), Luma(x));
		x = max(x - shadowLift * mask, 0.0f);
	}

	return x / max(g_Grade1.z, 1.0e-3f);
}

// 角丸の四角。中で1、外で0。
float RoundRectMask(float2 p, float2 center, float2 halfSize, float corner, float soft)
{
	float2 d = abs(p - center) - halfSize + corner;
	float dist = length(max(d, 0.0f)) + min(max(d.x, d.y), 0.0f) - corner;
	return 1.0f - smoothstep(-soft, soft, dist);
}

// 映り込み用の架空の撮影スタジオ。r はカメラ基準の方向（x右・y上・z奥）。
// 商品撮影と同じく「暗い部屋に光源を数枚だけ置く」作りにする。周りが明るいと
// ガラス全体に空色が乗って白っぽく浅くなるため、映るのは光源の形だけにする。
// カメラ側（z=-1）を原点にした立体射影の平面で形を決めるので、球の縁へ行くほど自然に回り込む。
struct StudioLights
{
	float3 ambient; // 暗い部屋の明るさ。フレネルで縁にだけ出る
	float key;      // 左上のソフトボックス
	float strip;    // 右の縦長ストリップライト
	float3 rim;     // 後ろからの縁取り光（色付き）
};

StudioLights SampleStudio(float3 r, float3 glow)
{
	StudioLights o;
	o.ambient = lerp(float3(0.006f, 0.007f, 0.012f), float3(0.07f, 0.085f, 0.12f), smoothstep(-0.35f, 0.70f, r.y));

	float2 p = r.xy / max(1.0f - r.z, 0.02f);

	// キー: 角の丸い四角。上ほど明るく、下へ抜ける。
	float2 keyC = float2(-0.40f, 0.43f);
	float2 keyH = float2(0.17f, 0.12f);
	float key = RoundRectMask(p, keyC, keyH, 0.07f, 0.010f);
	key *= lerp(0.45f, 1.0f, saturate((p.y - (keyC.y - keyH.y)) / (keyH.y * 2.0f)));
	o.key = key;

	// ストリップ: 右側に細く縦長。二灯にすると一気に「撮影した物」らしくなる。
	o.strip = RoundRectMask(p, float2(0.66f, 0.02f), float2(0.045f, 0.34f), 0.04f, 0.010f);

	// 後ろ左右からの縁取り光。輪郭に細い三日月で出る。
	// 射影平面の遠く（球の輪郭ぎりぎり）にだけ置く。内側まで広げると縁の帯全体が灰色に濁る。
	float rimR = RoundRectMask(p, float2(6.5f, 2.0f), float2(2.0f, 6.0f), 0.8f, 1.2f);
	float rimL = RoundRectMask(p, float2(-6.5f, -1.0f), float2(2.0f, 5.0f), 0.8f, 1.2f);
	o.rim = glow * (rimR * 2.0f + rimL * 0.9f);
	return o;
}

// 球の中心を通り、カメラへ向いた板とレイの交点。板の上の座標を半径1で返す。
float2 PlaneLocal(float3 origin, float3 dir, float3 center, float3 n, float3 ax, float3 ay, float radius)
{
	float denom = dot(dir, n);
	denom = (denom < 0.0f) ? min(denom, -1.0e-3f) : max(denom, 1.0e-3f);
	float t = dot(center - origin, n) / denom;
	float3 h = origin + dir * t - center;
	return float2(dot(h, ax), dot(h, ay)) / radius;
}

// 板の座標から画像のUVへ。zoom=1で「水晶の直径 = 画像の高さ」になり、画像の中央が水晶の中央に来る。
float2 LocalToUv(float2 local, float zoom, float aspect)
{
	return float2(0.5f + local.x * 0.5f / (zoom * aspect), 0.5f - local.y * 0.5f / zoom);
}

// sRGBチャンク付きのPNGは、読み込み時にDirectXTexの変換で一度リニア化された上に、
// sRGBのSRVでもう一度デコードされる（暗く濃くなる）。その場合だけ1回分を戻す。
float3 SampleImage(float2 uv, float lod)
{
	float3 c = g_Tex.SampleLevel(g_Sampler, uv, lod).rgb;
	if (g_Misc2.w > 0.5f)
	{
		c = max(c, 0.0f);
		c = lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
	}
	return c;
}

float3 SampleScene(float2 local, float zoom, float aspect, float lod, float3 fallback)
{
	float2 uv = LocalToUv(local, zoom, aspect);
	float3 c = SampleImage(uv, lod);
	// 画像の外は端の色が伸びるので、深いガラス色へ逃がす。
	float outside = max(abs(uv.x - 0.5f), abs(uv.y - 0.5f)) - 0.5f;
	return lerp(fallback, c, 1.0f - smoothstep(-0.02f, 0.03f, outside));
}

// 中に漂うきらめき。セルごとに1粒だけ置き、瞬かせる。
float Sparkles(float2 p, float time, float seed)
{
	float acc = 0.0f;
	[unroll]
	for (int layer = 0; layer < 2; ++layer)
	{
		float scale = (layer == 0) ? 5.0f : 9.0f;
		float rise = (layer == 0) ? 0.06f : 0.10f;
		float2 g = p * scale + float2(seed * 17.31f + layer * 5.7f, -time * rise * scale);
		float2 cell = floor(g);
		float2 f = frac(g) - 0.5f;
		float h = Hash21(cell + seed * 3.17f + layer * 31.7f);
		if (h > 0.86f)
		{
			float2 offset = (float2(Hash21(cell + 3.1f), Hash21(cell + 7.7f)) - 0.5f) * 0.6f;
			float2 d = f - offset;
			float twinkle = 0.5f + 0.5f * sin(time * (1.4f + h * 3.0f) + h * 40.0f);
			twinkle = twinkle * twinkle * twinkle;
			float core = exp(-dot(d, d) * 1400.0f);
			float star = exp(-abs(d.x) * 90.0f) * exp(-abs(d.y) * 10.0f)
					   + exp(-abs(d.y) * 90.0f) * exp(-abs(d.x) * 10.0f);
			acc += (core * 1.4f + star * 0.35f) * twinkle * ((layer == 0) ? 1.0f : 0.55f);
		}
	}
	return acc;
}

float4 main(PSInput input) : SV_TARGET
{
	float time = g_CamPos.w;
	float opacity = saturate(g_CamFwd.w);
	if (opacity <= 0.001f) discard;

	float focus = saturate(g_CamUp.w);
	float locked = saturate(g_GlassColor.w);
	float haloStrength = max(g_GlowColor.w, 0.0f);
	float3 glassColor = g_GlassColor.rgb;
	float3 glow = g_GlowColor.rgb;
	float zoom = max(g_Image.x, 0.1f);
	float aspect = max(g_CamRight.w, 0.1f);
	float lod = g_Misc.x;
	bool hasImage = g_Misc2.z > 0.0f;
	float ior = max(abs(g_Misc2.z), 1.0f);

	// ---- このピクセルのレイ ----
	float3 camPos = g_CamPos.xyz;
	float3 fwd = normalize(g_CamFwd.xyz);
	float3 camRight = normalize(g_CamRight.xyz);
	float3 camUp = normalize(g_CamUp.xyz);
	float2 ndc = float2(input.UV.x * 2.0f - 1.0f, 1.0f - input.UV.y * 2.0f);
	float3 D = normalize(fwd + g_CamRight.xyz * ndc.x + g_CamUp.xyz * ndc.y);

	float3 C = g_Sphere.xyz;
	float R = max(g_Sphere.w, 1.0e-4f);
	float3 oc = camPos - C;
	float b = dot(oc, D);
	float ocLen2 = dot(oc, oc);
	// 球の中心からレイまでの距離（半径=1）。1未満なら当たっている。
	float q = sqrt(max(ocLen2 - b * b, 0.0f)) / R;
	float aa = max(fwidth(q), 1.0e-5f);
	bool inside = ocLen2 < R * R;

	// 画像を立てる板。カメラ基準の右・上を板へ落として、画像が画面に対して正立するようにする。
	float3 n = (ocLen2 > 1.0e-8f) ? normalize(oc) : -fwd;
	float3 ax = camRight - n * dot(camRight, n);
	ax = (dot(ax, ax) > 1.0e-8f) ? normalize(ax) : camRight;
	float3 ay = normalize(cross(ax, n));
	if (dot(ay, camUp) < 0.0f) ay = -ay;

	// 決定演出で水晶がカメラを飲み込んだ後は、中の景色だけを見せる。
	if (inside)
	{
		float2 localIn = PlaneLocal(camPos, D, C, n, ax, ay, R);
		float3 imgIn = hasImage ? SampleScene(localIn, zoom, aspect, 0.0f, glassColor) : glassColor;
		return float4(CompensateTonemap(imgIn * g_Image.w), opacity);
	}

	// ---- 台座の上面（接地の影と集光） ----
	// 水晶の外側でも、台座の上面に当たるピクセルはここで影と光を落とす。
	float baseShadowA = 0.0f;
	float baseCausticA = 0.0f;
	if (g_Base.w > 0.0f && camPos.y > g_Base.y && D.y < -1.0e-4f)
	{
		float tPlane = (g_Base.y - camPos.y) / D.y;
		float3 H = camPos + D * tPlane;
		float2 rel = H.xz - g_Base.xz;
		float onTop = 1.0f - smoothstep(g_Base.w * 0.94f, g_Base.w, length(rel));
		if (onTop > 0.0f)
		{
			// 真下に柔らかい丸い影。接地点ほど濃い。
			float dc = length(rel) / R;
			baseShadowA = exp(-dc * dc * 3.2f) * saturate(g_BaseParam.x) * onTop;
			// 水晶を通った光は、光源と反対側（手前やや右）の台座に集まって明るい斑点になる。
			float2 toCam = -normalize(float2(fwd.x, fwd.z) + 1.0e-5f);
			float2 rightH = normalize(float2(camRight.x, camRight.z) + 1.0e-5f);
			float2 spot = g_Base.xz + (toCam * 0.42f + rightH * 0.22f) * R;
			float2 ds = (H.xz - spot) / R;
			float causticWobble = 0.85f + 0.15f * sin(time * 1.3f);
			baseCausticA = exp(-dot(ds, ds) * 26.0f) * g_BaseParam.y * onTop * causticWobble * (1.0f - locked * 0.7f);
			baseShadowA *= 1.0f - saturate(baseCausticA);
		}
	}
	bool baseHit = (baseShadowA + baseCausticA) > 0.002f;

	float haloReach = (haloStrength * focus > 0.001f) ? 0.35f : 0.06f;
	bool sphereNear = (b <= 0.0f) && q <= 1.0f + max(haloReach, aa * 2.0f);
	if (!sphereNear && !baseHit) discard;

	// ---- 球との交点 ----
	float coverage = saturate((1.0f - q) / aa + 0.5f);
	float qs = min(q, 0.9995f);
	float halfChord = sqrt(1.0f - qs * qs) * R;
	float3 P = camPos + D * (-b - halfChord);
	float3 N = normalize(P - C);
	float NdotV = saturate(dot(N, -D));
	// 水晶の上の2D位置（画面の右・上、半径1）。光の配置に使う。
	float2 s = float2(dot(P - C, ax), dot(P - C, ay)) / R;

	// ---- 中の景色 ----
	// 表面で屈折したレイで覗くので、中央は少し拡大され、縁へ行くほど景色がぎゅっと寄る。
	// この「縁の詰まり」がガラス玉の厚みとして見える。中央は正立のまま歪まない。
	float2 localStraight = PlaneLocal(camPos, D, C, n, ax, ay, R);
	float3 T = refract(D, N, 1.0f / ior);
	float2 localRefr = (dot(T, T) > 1.0e-6f) ? PlaneLocal(P, T, C, n, ax, ay, R) : localStraight;
	float2 local = lerp(localStraight, localRefr, saturate(g_Image.y));

	float3 deep = glassColor * 0.35f;
	float imgLod = lod + locked * g_Misc.z;
	float3 img = glassColor;
	if (hasImage)
	{
		// 縁ほど色ずれ（分光）を強める。中央はくっきりのまま。
		float ca = g_Image.z * smoothstep(0.35f, 1.0f, qs);
		img.r = SampleScene(local * (1.0f + ca), zoom, aspect, imgLod, deep).r;
		img.g = SampleScene(local, zoom, aspect, imgLod, deep).g;
		img.b = SampleScene(local * (1.0f - ca), zoom, aspect, imgLod, deep).b;
	}

	// 色を締める。ガラス越しに見た景色は彩度とコントラストが上がって見える方が「宝石の中」らしい。
	float vibrance = saturate(g_Misc2.y);
	float lum = Luma(img);
	img = max(lerp(lum.xxx, img, 1.0f + vibrance * 0.45f), 0.0f);
	img = pow(max(img, 0.0f), 1.0f + vibrance * 0.08f);
	img *= g_Image.w * lerp(0.88f, 1.0f, focus);
	// 暗い所は黒く潰さず、ガラスの中の深い色として残す。暗い構図の画像でも水晶が黒い玉にならない。
	img += glassColor * 0.9f * (1.0f - saturate(Luma(img) * 3.0f));

	// 未開放は曇りガラス。色を抜いて乳白色の霧をかけ、細かい粒を乗せる。
	// 暗く沈めると泥のような色になるので、明るさは落としすぎずコントラストだけ潰す。
	lum = Luma(img);
	float3 frost = lerp(lum * float3(0.82f, 0.88f, 1.0f), float3(0.34f, 0.38f, 0.48f), 0.45f);
	img = lerp(img, frost, locked);
	img += (Hash21(local * 311.0f) - 0.5f) * 0.035f * locked;

	// 中心から外へ向けて光が落ちる。球の中に奥行きができる。
	img *= lerp(1.0f, 0.78f, smoothstep(0.30f, 0.85f, qs));

	// ---- 縁の厚み ----
	// 本物の水晶玉の縁には、全反射した小さく逆さまの景色が暗い帯の中に映る。
	// これがあるだけで「ガラスの塊」に見えるので、景色を点対称に縮めて暗く敷く。
	float band = smoothstep(0.80f, 0.94f, qs);
	float3 inverted = deep;
	if (hasImage)
	{
		inverted = SampleScene(-s * 0.62f, zoom, aspect, imgLod + 1.0f, deep);
		inverted = lerp(inverted, Luma(inverted).xxx, 0.3f + 0.5f * locked);
	}
	float3 glassHue = glassColor / max(max(glassColor.r, glassColor.g), max(glassColor.b, 1.0e-3f));
	float3 rimBody = deep + inverted * glassHue * 0.11f * (1.0f - smoothstep(0.95f, 0.995f, qs));
	img = lerp(img, rimBody, band * saturate(g_Misc2.x));

	// ---- 中の光 ----
	// 光は左上から入るので、球の中で集まった光は反対側（右下）の縁の内側に溜まる。
	float2 lightDir2 = normalize(float2(-0.55f, 0.85f));
	float sLen = length(s);
	float2 sDir = (sLen > 1.0e-4f) ? (s / sLen) : float2(0.0f, 0.0f);
	float opposite = saturate(dot(sDir, -lightDir2));
	// 縁の帯の内側に細い三日月で出す。広げると白いもやになって水晶が濁って見える。
	float causticBand = smoothstep(0.76f, 0.87f, qs) * (1.0f - smoothstep(0.89f, 0.95f, qs));
	float causticWave = 0.85f + 0.15f * sin(time * 1.1f + atan2(s.y, s.x) * 6.0f);
	float caustic = causticBand * pow(opposite, 6.0f) * causticWave * g_Light.y * (1.0f - locked * 0.7f);

	float F = 0.04f + 0.96f * pow(1.0f - NdotV, 5.0f);
	float3 color = img * (1.0f - F);
	color += lerp(glow, float3(1.0f, 0.96f, 0.86f), 0.25f) * 1.3f * caustic;

	// 浮遊するきらめき。景色の板の上に置くので、中に漂って見える。
	float sparkle = Sparkles(local, time, g_Light.w);
	sparkle *= g_Light.z * lerp(0.30f, 1.0f, focus) * (1.0f - locked) * (1.0f - smoothstep(0.70f, 0.85f, qs));
	color += lerp(glow, float3(1.0f, 1.0f, 1.0f), 0.7f) * sparkle;

	// ---- 表面の映り込み ----
	float3 Rw = reflect(D, N);
	float3 Rc = float3(dot(Rw, camRight), dot(Rw, camUp), dot(Rw, fwd));
	StudioLights studio = SampleStudio(Rc, glow);
	float3 spec = (studio.ambient + studio.rim) * F * g_Misc.y;
	// 光源は部屋よりずっと明るいので、フレネルが小さい正面でもくっきり映る。
	spec += float3(1.0f, 0.985f, 0.96f) * (studio.key * 16.0f + studio.strip * 11.0f) * F * g_Light.x;
	// 太陽の点光。キーライトの角に寄せた硬い光と、その周りの柔らかい光の2段。
	float3 glintDir = normalize(float3(-0.62f, 0.70f, -0.36f));
	float glintDot = saturate(dot(Rc, glintDir));
	spec += (pow(glintDot, 2400.0f) * 8.0f + pow(glintDot, 160.0f) * 0.30f) * g_Light.x;
	// 裏面で返ったキーライト。表の窓と点対称の位置に、小さく弱く出る。
	float2 back = s - float2(0.42f, -0.50f);
	spec += float3(0.92f, 0.96f, 1.0f) * exp(-dot(back, back) * 60.0f) * 0.22f * g_Light.x * (1.0f - locked * 0.5f);
	// 明るい所だけ肩をつけて、白飛びの縁を作らない。
	color += 1.0f - exp(-spec);

	// 輪郭の内側にごく細い光の縁取り。
	float rimLine = smoothstep(0.965f, 0.997f, qs);
	color += glow * rimLine * 0.35f * lerp(0.6f, 1.0f, focus);

	// 選んだ瞬間に斜めの光の帯が1回走る。
	float sweep = g_Misc.w;
	if (sweep > 0.0f)
	{
		float k = s.x * 0.8f + s.y * 0.6f;
		float pos = lerp(-1.5f, 1.5f, sweep);
		float x = (k - pos) * 7.0f;
		float bandS = exp(-x * x);
		color += float3(1.0f, 1.0f, 1.0f) * bandS * 0.32f * sin(sweep * kPi) * (1.0f - band * 0.6f);
	}

	// ---- 外側 ----
	// すぐ外に細い影の縁を入れて、背景から水晶を切り離す。選択中はその外へ淡い光をにじませる。
	float d = max(q - 1.0f, 0.0f);
	float shadowA = exp(-d * 60.0f) * 0.35f * (1.0f - coverage);
	float haloA = 0.0f;
	if (haloStrength * focus > 0.001f)
	{
		haloA = exp(-d * 9.0f) * haloStrength * focus * (1.0f - locked * 0.6f) * (1.0f - exp(-d * 40.0f));
		haloA *= 0.88f + 0.12f * sin(time * 1.8f);
		haloA = saturate(haloA) * (1.0f - coverage);
	}
	if (b > 0.0f) { shadowA = 0.0f; haloA = 0.0f; }
	float3 baseLight = lerp(glow, float3(1.0f, 0.95f, 0.82f), 0.6f);
	float shadowSum = shadowA + baseShadowA * (1.0f - coverage);
	float lightSum = haloA + baseCausticA * (1.0f - coverage);
	float outerA = saturate(shadowSum + lightSum);
	float3 outerC = (haloA * glow + baseCausticA * (1.0f - coverage) * baseLight) / max(shadowSum + lightSum, 1.0e-4f);

	float outA = coverage + outerA * (1.0f - coverage);
	if (outA <= 1.0e-4f) discard;
	float3 outC = (color * coverage + outerC * outerA * (1.0f - coverage)) / outA;
	return float4(CompensateTonemap(max(outC, 0.0f)), saturate(outA) * opacity);
}
