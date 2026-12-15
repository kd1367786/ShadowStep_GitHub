// 宇宙の空に浮かぶ天体（巨星・輪・衛星・遠くの小さな惑星・小惑星）を glTF メッシュで描く。
// StandardShader::DrawSkyBodies が、空（Skybox_PS）を描いた直後に呼ぶ。
//
// 空と同じく「無限遠」の物として描く:
//   - 位置はカメラからの相対（平行移動しない）。回転だけを効かせる。
//   - 深度は遠平面のごくわずか手前（kSkyBodyDepth）。深度テスト LESS_EQUAL で、物の裏には出ない。
//     不透明な天体（巨星・衛星・小惑星・輪）はこの深度を書き込む。空（1.0）と区別できるので、
//     太陽のグレア（SunGlare_PS）が「天体が太陽を隠している」ことを判定できる。
//     値は 0.999999 以上なので、フォグ・ライティングなど他の処理からは今までどおり「空」に見える。
//     天体どうしは同じ深度なので LESS_EQUAL で全部通り、前後は描く順番で決まる（従来どおり）。
//   - 天体どうしの前後は、C++ 側が奥から順に描くことで決める（輪は巨星の奥半分と手前半分に分けて 2 回描く）。
//
// 座標は「環境空間」（Skybox_PS の RotateEnvironmentY を掛けた後の向き）。太陽の向きもこの空間。
// 模様はテクスチャ（Asset/Model/MyGame/エフェクト/SpaceBodies/make_space_bodies.py が作る）。
// 光の当たり方（明暗の境・大気の縁・輪の影・食）はここで計算する。

cbuffer CameraCB : register(b0)
{
	float4x4 mView;
	float4x4 mProj;
}

cbuffer SkyBodyCB : register(b3)
{
	row_major float4x4 gModel; // モデル → 環境空間（カメラ相対。単位球の上に並べた大きさ）
	float4 gSunDir;   // xyz = 太陽の向き（環境空間）, w = 天体の量（0..1）
	float4 gSunLight; // rgb = 太陽の光, w = 露出（gEnvironmentExposure * gSkyboxIntensity）
	float4 gFill;     // rgb = 夜側の持ち上げ, w = 鏡の地面の量
	float4 gBody;     // xyz = この天体の中心, w = 半径
	float4 gPlanet;   // xyz = 巨星の中心, w = 巨星の半径
	float4 gAxis;     // xyz = 巨星の自転軸（輪の面の法線）, w = 輪の内径（巨星の半径 = 1）
	float4 gRing;     // x = 輪の外径, y = 輪の濃さ, z = 輪の半分（-1 奥, +1 手前, 0 全部）, w = 描き方
	float4 gAtmos;    // rgb = 大気の色, w = 実時間（秒）
	float4 gTint;     // rgb = 色の掛け算, w = 1 なら鏡に映った側
	float4 gExtra;    // rgb = 輪の色（巨星）/ 巨星の照り返し（衛星）/ 縁の色（遠くの惑星）, w = 環境の Y 回転
}

Texture2D g_baseTex : register(t0);
Texture2D g_ringTex : register(t2); // 巨星: 輪の影に使う輪のテクスチャ
SamplerState g_samp : register(s0);
SamplerState g_sampClamp : register(s3);

static const int kModeGasGiant = 0;
static const int kModeRing = 1;
static const int kModeMoon = 2;
static const int kModeFarPlanet = 3;
static const int kModeAsteroid = 4;
static const int kModeHalo = 5;

struct VSIn
{
	float3 pos : POSITION;
	float3 normal : NORMAL;
	float2 uv : TEXCOORD0;
};

struct PSIn
{
	float4 pos : SV_POSITION;
	float3 envPos : TEXCOORD0;
	float3 envNormal : TEXCOORD1;
	float2 uv : TEXCOORD2;
};

// 環境空間 → ワールド（RotateEnvironmentY の逆回転）。
float3 EnvToWorld(float3 v)
{
	float s, c;
	sincos(gExtra.w, s, c);
	return float3(c * v.x - s * v.z, v.y, s * v.x + c * v.z);
}

PSIn VSMain(VSIn input)
{
	PSIn o;
	float3 envPos = mul(float4(input.pos, 1.0f), gModel).xyz;
	o.envPos = envPos;
	o.envNormal = mul(float4(input.normal, 0.0f), gModel).xyz;
	o.uv = input.uv;

	// 鏡に映った側は、上下を折り返した位置へ描く（光の計算は元の位置のまま）。
	float3 raster = envPos;
	if (gTint.w > 0.5f)
		raster.y = -raster.y;

	float3 viewPos = mul(float4(EnvToWorld(raster), 0.0f), mView).xyz;
	float4 clip = mul(float4(viewPos, 1.0f), mProj);
	clip.z = clip.w * 0.9999996f; // 遠平面のわずか手前（kSkyBodyDepth）。他の処理からは空に見える。
	o.pos = clip;
	return o;
}

// 光源方向 lightDir へ向かう半直線が球に遮られる度合い（1 = 日向）。
float SphereShadow(float3 p, float3 lightDir, float3 center, float radius)
{
	float3 oc = center - p;
	float b = dot(lightDir, oc);
	if (b <= 0.0f)
		return 1.0f;
	float perp = sqrt(max(dot(oc, oc) - b * b, 0.0f));
	return smoothstep(radius * 0.94f, radius * 1.06f, perp);
}

void BuildTangentFrame(float3 n, out float3 t, out float3 b)
{
	float3 ref = (abs(n.y) < 0.95f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
	t = normalize(cross(ref, n));
	b = cross(n, t);
}

// 巨星の表面に落ちる輪の影（1 = 影なし）。
float RingShadeOnPlanet(float3 p, float3 sunDir)
{
	float3 C = gPlanet.xyz;
	float R = gPlanet.w;
	float3 axis = gAxis.xyz;
	float sd = dot(sunDir, axis);
	if (abs(sd) < 1.0e-3f)
		return 1.0f;
	float ts = dot(C - p, axis) / sd;
	if (ts <= 0.0f)
		return 1.0f;
	float r = length(p + sunDir * ts - C) / R;
	float u = (r - gAxis.w) / max(gRing.x - gAxis.w, 1.0e-3f);
	if (u <= 0.0f || u >= 1.0f)
		return 1.0f;
	float density = g_ringTex.SampleLevel(g_sampClamp, float2(lerp(0.002f, 0.998f, u), 0.5f), 0.0f).a;
	return 1.0f - density * gRing.y * 0.85f;
}

float4 PSMain(PSIn input) : SV_TARGET
{
	float3 x = input.envPos;
	float t = length(x);
	float3 dir = x / max(t, 1.0e-6f);

	// 鏡の地面: 地平線より下は空が上の空を写しているので、本物は上だけ、映り込みは下だけに出す。
	const bool mirroredPass = gTint.w > 0.5f;
	const float mirror = gFill.w;
	if (mirroredPass)
		clip(dir.y);
	else if (mirror > 0.001f)
		clip(dir.y);

	const int mode = (int)round(gRing.w);
	const float3 sunDir = gSunDir.xyz;
	const float amount = gSunDir.w;
	const float3 sunLight = gSunLight.rgb;
	const float3 fill = gFill.rgb;
	const float3 C = gPlanet.xyz;
	const float R = gPlanet.w;

	float3 col = 0.0f;
	float alpha = amount;

	if (mode == kModeHalo)
	{
		// 巨星のまわりの淡い大気の光（円盤の外側だけ）。加算。
		float b = dot(dir, C);
		float perp = sqrt(max(dot(C, C) - b * b, 0.0f));
		float outside = perp - R;
		if (outside < 0.0f || b <= 0.0f)
			discard;
		float3 q = normalize(dir * b - C);
		float facing = saturate(dot(q, sunDir) * 0.65f + 0.35f);
		float halo = exp(-outside / (R * 0.07f));
		col = gAtmos.rgb * halo * facing * 0.30f * amount;
		alpha = 0.0f;
	}
	else if (mode == kModeRing)
	{
		// 巨星より奥の半分 / 手前の半分だけを描く（輪の内径は巨星より外なので、視線の上の位置で分けられる）。
		float b = dot(dir, C);
		if (gRing.z < -0.5f && t <= b)
			discard;
		if (gRing.z > 0.5f && t > b)
			discard;
		float4 tex = g_baseTex.Sample(g_samp, input.uv);
		float density = tex.a * gRing.y;
		if (density <= 0.002f)
			discard;
		float shadow = SphereShadow(x, sunDir, C, R);
		float lit = 0.30f + 0.70f * abs(dot(gAxis.xyz, sunDir));
		// 太陽の向こう側から見ると、輪の塵が光を散らして明るく光る。
		float forward = pow(saturate(dot(dir, sunDir)), 6.0f) * 0.8f;
		col = tex.rgb * gTint.rgb * (sunLight * (lit + forward) * shadow * 0.85f + fill * 2.0f);
		alpha = density * amount;
	}
	else
	{
		float3 albedo = g_baseTex.Sample(g_samp, input.uv).rgb * gTint.rgb;
		// 球の天体は形が球なので、法線は中心からの向きで滑らかに取る。でこぼこのある物はメッシュの法線。
		float3 n = (mode == kModeGasGiant || mode == kModeFarPlanet)
			? normalize(x - gBody.xyz)
			: normalize(input.envNormal);
		float ndl = dot(n, sunDir);
		float view = saturate(dot(n, -dir));

		if (mode == kModeGasGiant)
		{
			float light = smoothstep(-0.12f, 0.40f, ndl);
			float ringShade = RingShadeOnPlanet(x, sunDir);
			// 縁は暗く（周縁減光）、明暗の境目は少し赤く。
			float limb = lerp(0.55f, 1.0f, pow(view, 0.45f));
			float3 terminator = lerp(float3(1.0f, 1.0f, 1.0f), float3(1.25f, 0.70f, 0.55f), smoothstep(0.45f, 0.0f, ndl) * light);
			col = albedo * (sunLight * terminator * light * ringShade * 0.95f + fill) * limb;
			// 夜側の極にかかるオーロラ。
			float3 e1, e2;
			BuildTangentFrame(gAxis.xyz, e1, e2);
			float lat = dot(n, gAxis.xyz);
			float aurora = smoothstep(0.80f, 0.95f, abs(lat)) * (1.0f - light) * (0.6f + 0.4f * sin(gAtmos.w * 0.9f + dot(n, e1) * 9.0f));
			col += gAtmos.rgb * aurora * 0.22f;
			// 大気の縁の光。日の当たる側ほど明るい。
			float rim = pow(1.0f - view, 3.2f);
			col += gAtmos.rgb * rim * (0.10f + 0.65f * saturate(ndl + 0.25f));
			// 太陽が巨星の向こうにある時、縁の大気が光を透かして細い光の輪になる。
			float backLit = pow(saturate(dot(dir, sunDir) * 0.5f + 0.5f), 6.0f);
			col += gAtmos.rgb * pow(rim, 1.6f) * backLit * 1.4f;
			// 夜側も真っ黒にはせず、輪の照り返しでうっすら形が読めるようにする。
			col += albedo * gExtra.rgb * 0.030f * (1.0f - light);
		}
		else if (mode == kModeMoon)
		{
			float shadow = SphereShadow(x, sunDir, C, R); // 巨星の影に入ると欠ける（食）
			col = albedo * (sunLight * smoothstep(-0.05f, 0.30f, ndl) * shadow + fill * 0.8f);
			// 巨星の照り返しで、夜側がうっすら色づく。
			col += gExtra.rgb * 0.035f * saturate(dot(n, normalize(C - gBody.xyz)));
		}
		else if (mode == kModeFarPlanet)
		{
			col = albedo * (sunLight * smoothstep(-0.10f, 0.35f, ndl) * 0.85f + fill);
			float rim = pow(1.0f - view, 3.0f);
			col += gExtra.rgb * rim * (0.20f + 0.50f * saturate(ndl + 0.3f));
		}
		else // kModeAsteroid
		{
			float shadow = SphereShadow(x, sunDir, C, R);
			float wrap = saturate((ndl + 0.08f) / 1.08f);
			col = albedo * (sunLight * wrap * shadow * 1.15f + fill * 1.6f);
			// 縁に少しだけ光を回して、暗い空の中でも輪郭が読めるようにする。
			col += albedo * sunLight * pow(1.0f - view, 4.0f) * saturate(ndl + 0.4f) * 0.35f;
		}
	}

	col *= gSunLight.w;
	if (mirroredPass)
	{
		// 水面の映り込みは少し暗く、地平線の近く（浅い角度）ほど明るく映る（Skybox_PS と同じ）。
		float grazing = 1.0f - saturate(dir.y);
		float reflectance = lerp(0.55f, 0.92f, grazing * grazing);
		col = lerp(col, col * reflectance * float3(0.92f, 0.95f, 1.0f), mirror);
	}
	return float4(max(col, 0.0f), saturate(alpha));
}
