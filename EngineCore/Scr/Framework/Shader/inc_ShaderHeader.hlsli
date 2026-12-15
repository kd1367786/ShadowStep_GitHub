// カメラ用定数バッファ。
cbuffer CameraCB : register(b0)
{
	float4x4 mView;
	float4x4 mProj;
	float4x4 mProjInv;
	float3 CamPos;
	int blank;

	// --- モーションベクトル対応（FSR3） ---
	// 前フレームの ViewProj（view*proj）。他の行列と同じく転置済み。
	float4x4 mPrevViewProj;
	// 内部解像度基準のジッター量（ピクセル）。
	float2 CurrJitterPixels;
	float2 PrevJitterPixels;
	// 内部描画サイズ（w,h）とその逆数。
	float2 RenderSize;
	float2 InvRenderSize;

	// Mesh Shader GPU culling 用の world 空間 frustum 6平面。
	// xyz = normalize済み法線, w = 距離。
	float4 g_FrustumPlanes[6];
	// x = enable, y = guard margin, z = HZB オクルージョンカリング有効, w = reserved。
	float4 g_FrustumCullParams;

	// HZB を構築したフレーム（＝前フレーム）の ViewProj。他の行列と同じく転置済み。
	// HZB は1フレーム遅れなので、判定は必ずこの行列で行う。
	float4x4 mHzbViewProj;
	// x = mip 数, y = HZB 幅, z = HZB 高さ, w = 保守マージン倍率（半径に掛ける）。
	float4 g_HzbParams;

	// シースルー（RuntimeSeeThrough）。メインカメラの CB にだけ値が入り、他の pass では強さ 0。
	// g_SeeThrough0: xyz = 透かす中心（ワールド）, w = 強さ 0..1
	// g_SeeThrough1: x = 半径(m), y = これより下は透かさない高さ, z = 縁のぼかし幅(比率), w = 中心で残す濃さ
	float4 g_SeeThrough0;
	float4 g_SeeThrough1;
}

// ObjectData: isSkinned までで16byte境界を保つ。
struct ObjectData
{
	float4x4 world;
	float4 color; // rgb: ベースカラー, a: アルファ

	float3 emissive;
	float metallic;

	float roughness;
	uint useTexture;
	uint isSkinned;
	uint pad;

	// 影を受ける側の調整値（オブジェクト単位）。
	// shadowReceiveStrength: 0..1。gShadowStrength と乗算する。
	// shadowSoftness: PCFカーネル倍率。1が標準、1より大きいほど柔らかい。
	float shadowReceiveStrength;
	float shadowSoftness;
	uint useNormalMap;
	uint useHeightMap;

	float pomHeightScale;
	float pomMinLayers;
	float pomMaxLayers;
	float pomMaxTexCoordOffset;
	float normalMapStrength;
	uint detailUvMode;          // 0=Mesh UV, 1=Local XY, 2=World XZ detail, 3/4/5=Shared Sheet XZ/XY/YZ (all maps)
	uint detailUvClampToEdge;
	// 既存pad枠をUV向き + タイル回数として使用。strideは旧ObjectDataと同じ。
	// bit0..1=向き, bit2=repeat, bit3..9=repeatX-1, bit10..16=repeatY-1, bit17=左右反転, bit18=上下反転。
	uint textureUvFlags;

	// Base / Normal / Height / MR / AO / Emissive 共通の画像使用範囲。
	// xy = scale、zw = offset。既定は (1,1,0,0)。
	float4 textureUvTransform;

	// 法線 / 高さマップで使う詳細UV。
	float4 detailUvTransform;
	float4 detailUvAnimation;

	uint useMetallicRoughnessMap;
	uint useOcclusionMap;
	uint useEmissiveMap;
	uint pbrFlagsPad;

	// 拡張PBRパラメータ。
	float4 pbrExtra0;
	float4 pbrExtra1;

	// ECSメッシュ変形用。
	// meshDeform0: x=有効, y=モード（1:風, 2:波, 3:波+風, 4:球モーフ, 5:草専用の風）, z=振幅, w=周波数。
	// meshDeform1: x=速度, y=現在時間, z=前回時間, w=位相。
	// meshDeform2: xz=風/波方向, y=風の強さ補正, w=波法線の反映量。
	// meshDeform3: x=風の高さ軸(0:X,1:Y,2:Z), y=根元座標, z=1/高さ, w=マスクカーブ。
	// meshDeform4: x=葉の根元側の最低揺れ量, y=完全固定する根元幅, z=位置ベクトル揺れの混合量, w=reserved。
	// meshDeform5: x=水面キラキラ強度, y=キラキラのワールドスケール, z=ハイライトの鋭さ, w=水面反射用Roughness上限。
	float4 meshDeform0;
	float4 meshDeform1;
	float4 meshDeform2;
	float4 meshDeform3;
	float4 meshDeform4;
	float4 meshDeform5;

	// 軸フェード。指定した軸に沿ってアルファを落とす汎用フェード。
	// x = 有効フラグ 兼 軸種別。0=無効 / 1=ローカルX / 2=ローカルY / 3=ローカルZ
	//     4=ワールドY / 5=カメラからの距離。
	// y = フェード開始（この位置で不透明）。
	// z = フェード終了（この位置で最も薄い）。
	// w = カーブの効き。1で線形、大きいほど終了側に薄い部分が長く残る。
	float4 axisFade;
	// x = 最低アルファ。完全に消さず薄く残したい時に使う。
	float4 axisFadeExtra;

	// オーラ（cmp_ModelAura）。モデルの形に沿って光る縁をadditiveで足す専用パスだけが使う。
	// aura0: x=有効, y=法線方向へ押し出す量(m), z=縁の鋭さ, w=強さ。
	// aura1: xyz=色, w=このオブジェクト固有の経過時間(秒)。
	// aura2: x=脈打ちの速さ(Hz), y=脈打ちの深さ(0..1), z=流れる帯の速さ(m/s), w=帯の細かさ(1/m)。
	// aura3: x=距離フェード開始(m), y=距離フェード終了(m), z=帯の強さ(0..1), w=縁の最低値。
	float4 aura0;
	float4 aura1;
	float4 aura2;
	float4 aura3;

	// ディゾルブ（cmp_ModelDissolve）。ノイズと上下方向の閾値で画素を切り抜き、境界を光らせる。
	// dissolve0: x=進行度(0=全部見える/1=全部消える。0以下は無効), y=光る縁の幅, z=方向成分の混ぜ具合(0..1),
	//            w=消える向き(+1=下から消える / -1=上から消える / 0=方向なし / 2=フェード: ノイズも縁も使わず全体を均一に薄める)。
	// dissolve1: xyz=縁の発光色(強さ込みのHDR), w=縁の手前を焦がす強さ(0..1)。
	// dissolve2: x=方向の下端(ワールドY), y=方向の上端(ワールドY), z=ノイズの細かさ(1/ローカル単位), w=経過時間(秒)。
	float4 dissolve0;
	float4 dissolve1;
	float4 dissolve2;

	// --- 前フレームのワールド行列（転置済み） ---
	float4x4 prevWorld;
};

// t1 : スキニング用データ。
StructuredBuffer<ObjectData> g_ObjectData : register(t32);

// ---- ディゾルブ ----
//
// プレイヤーのゲーム開始・ゲームオーバー・リトライで、体がノイズ状に崩れて消える／現れる演出に使う。
// 軸フェードと同じく不透明パスのまま clip で間引くので、Lit の遅延G-Bufferでも Unlit / Cartoon でも同じように効く。
//
// 頂点側ではノイズ座標と「上下のどこにいるか」だけを出し、ノイズと閾値は画素側で計算する。
// ノイズまで頂点で作ると、頂点の少ないモデルで崩れ方が三角形の形にそろってしまう。
//
// coord : xyz=ノイズ座標(ローカル), w=方向の値(0..1。小さいほど先に消える)
// param : x=進行度, y=縁の幅, z=方向成分の混ぜ具合, w=焦げの強さ
// color : rgb=縁の発光色, a=未使用
void BuildDissolveVaryings(ObjectData obj, float3 localPos, out float4 coord, out float4 param, out float4 color)
{
	coord = float4(0.0f, 0.0f, 0.0f, 0.0f);
	param = float4(0.0f, 0.0f, 0.0f, 0.0f);
	color = float4(0.0f, 0.0f, 0.0f, 0.0f);
	// 指定していないモデルは x=0 のまま渡し、画素側で素通りさせる。
	if (!(obj.dissolve0.x > 0.0f)) return;

	// 上下の順番はワールドの高さで決める（dissolve2.xy はワールドY）。
	// ローカル座標のままだと、スキンメッシュ（骨の単位・向きが本体と違う）やノードごとに座標系が違う部品で
	// 体の上下が範囲と合わず、体が塊ごとに分かれて現れていた。
	const float worldY = mul(float4(localPos, 1.0f), obj.world).y;
	float denom = obj.dissolve2.y - obj.dissolve2.x;
	if (abs(denom) < 1.0e-5f) denom = 1.0e-5f;
	const float h = saturate((worldY - obj.dissolve2.x) / denom);
	const float dir = obj.dissolve0.w;
	const float s = (dir > 0.5f) ? h : ((dir < -0.5f) ? (1.0f - h) : 0.5f);

	// ノイズをゆっくり上へ流し、止まった体でも縁がちらちら燃えているように見せる。
	coord.xyz = localPos * obj.dissolve2.z + float3(0.0f, -obj.dissolve2.w * 0.6f, 0.0f);
	coord.w = s;
	// フェードは方向の値を使わないので、ここを目印(-1)にして画素側へ伝える。
	if (dir > 1.5f) coord.w = -1.0f;
	param = float4(saturate(obj.dissolve0.x), max(obj.dissolve0.y, 0.0f), saturate(obj.dissolve0.z), saturate(obj.dissolve1.w));
	color = float4(max(obj.dissolve1.xyz, 0.0f), 0.0f);
}

float DissolveHash3(float3 p)
{
	p = frac(p * 0.3183099f + 0.1f);
	p *= 17.0f;
	return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float DissolveValueNoise3(float3 p)
{
	const float3 i = floor(p);
	const float3 f = frac(p);
	const float3 u = f * f * (3.0f - 2.0f * f);
	return lerp(
		lerp(lerp(DissolveHash3(i + float3(0, 0, 0)), DissolveHash3(i + float3(1, 0, 0)), u.x),
			 lerp(DissolveHash3(i + float3(0, 1, 0)), DissolveHash3(i + float3(1, 1, 0)), u.x), u.y),
		lerp(lerp(DissolveHash3(i + float3(0, 0, 1)), DissolveHash3(i + float3(1, 0, 1)), u.x),
			 lerp(DissolveHash3(i + float3(0, 1, 1)), DissolveHash3(i + float3(1, 1, 1)), u.x), u.y),
		u.z);
}

// フェード用の間引き。ApplyAlphaDither と同じ 8x8 Bayer だが、TAA のジッターでフレームごとに並びをずらす。
// 並びが画面に固定されたままだと、TAA で均しても同じ画素が抜け続けて網目が残る。
// ずらせば蓄積で本当の半透明に近づく。TAA が無い時はジッターが 0 なので、固定の並びのまま。
void DissolveFadeDither(float alpha, float2 screenPos)
{
	if (alpha >= 0.999f) return;
	const uint2 shift = (uint2)floor(frac(CurrJitterPixels * 0.5f + 0.5f) * 8.0f);
	const uint2 p = ((uint2)screenPos + shift * uint2(3u, 5u)) & 7u;
	const uint xc = p.x ^ p.y;
	uint b = 0u;
	b = (b << 1) | ((p.y >> 0) & 1u); b = (b << 1) | ((xc >> 0) & 1u);
	b = (b << 1) | ((p.y >> 1) & 1u); b = (b << 1) | ((xc >> 1) & 1u);
	b = (b << 1) | ((p.y >> 2) & 1u); b = (b << 1) | ((xc >> 2) & 1u);
	clip(alpha - (float(b) + 0.5f) / 64.0f);
}

// 画素側。消える画素はここで clip する。
// 戻り値: x=縁の光(0..1), y=縁の手前の焦げ(0..1)。指定が無ければ (0,0) で何もしない。
float2 ApplyDissolve(float4 coord, float4 param, float2 screenPos)
{
	const float amount = param.x;
	if (amount <= 0.0f) return float2(0.0f, 0.0f);
	if (amount >= 1.0f)
	{
		clip(-1.0f);
		return float2(0.0f, 0.0f);
	}

	// フェード: 崩れる形を作らず、全体を均一に薄める。縁の光も焦げも出さない。
	if (coord.w < -0.5f)
	{
		DissolveFadeDither(1.0f - amount, screenPos);
		return float2(0.0f, 0.0f);
	}

	// 3オクターブ。大きな崩れの形に細かい欠けを重ね、縁が滑らかな等高線にならないようにする。
	float n = DissolveValueNoise3(coord.xyz) * 0.55f
		+ DissolveValueNoise3(coord.xyz * 2.07f + 17.0f) * 0.30f
		+ DissolveValueNoise3(coord.xyz * 4.13f + 41.0f) * 0.15f;
	// 値ノイズの和は中央に寄るので、0..1 へ広げてから使う。
	n = saturate((n - 0.22f) / 0.56f);

	// ノイズだけだと全身が同時にまだらに消えるだけで「流れ」が出ないため、上下方向の値を混ぜる。
	const float v = lerp(n, coord.w, param.z);

	// 進行度0で何も消えず縁も出ない、1で縁ごと全部消えるよう、閾値を縁の幅ぶん広げて動かす。
	const float edge = max(param.y, 1.0e-3f);
	const float threshold = lerp(-edge, 1.0f + 1.0e-3f, amount);
	const float d = v - threshold;
	clip(d);

	const float glow = 1.0f - saturate(d / edge);
	const float charred = 1.0f - saturate(d / (edge * 2.5f));
	return float2(glow * glow, charred * param.w);
}

// ---- 軸フェード ----
//
// 指定した軸に沿ってアルファを落とす汎用フェード。
// 地形ブロックの側面を下ほど薄く、エフェクトの先端を薄く、遠景を距離で薄く、
// といった用途を1つの仕組みで賄う。
//
// 頂点側で「開始から終了までのどこにいるか」だけを出し、カーブは画素側で掛ける。
// この t は位置に対して線形なので、補間しても厳密に正しい。
// 逆に pow まで頂点側で掛けると、板ポリのように頂点が少ない面で形が崩れる。
float4 BuildAxisFadeParam(
	float4 axisFade,
	float4 axisFadeExtra,
	float3 localPos,
	float3 worldPos,
	float3 camPos)
{
	// axisFadeExtra.y は「透明」指定のフラグ。
	// ONならベース画像のアルファも濃さとして使う。
	// 2 はガラス（LitGlass パス）。ディザで間引かず、アルファをそのまま出力してブレンドする。
	const float transparentFlag = (axisFadeExtra.y > 1.5f) ? 2.0f : ((axisFadeExtra.y > 0.5f) ? 1.0f : 0.0f);

	const int mode = (int)(axisFade.x + 0.5f);
	// 軸フェード無し。curve に負を入れて「軸なし」を示す。
	if (mode <= 0) return float4(0.0f, -1.0f, 0.0f, transparentFlag);
	// シースルー（StandardShader がカメラとプレイヤーの間にある物だけに付ける）。
	// 判定は画素側でワールド座標から行うので、ワールド座標をそのまま渡し、w の -6 で印を付ける。
	if (mode == 6) return float4(worldPos, -6.0f);

	float coord;
	if (mode == 1)      coord = localPos.x;
	else if (mode == 2) coord = localPos.y;
	else if (mode == 3) coord = localPos.z;
	else if (mode == 4) coord = worldPos.y;
	else                coord = length(worldPos - camPos);

	const float start = axisFade.y;
	const float end = axisFade.z;
	float denom = end - start;
	if (abs(denom) < 1.0e-5f) denom = 1.0e-5f;

	return float4((coord - start) / denom, max(axisFade.w, 0.01f), saturate(axisFadeExtra.x), transparentFlag);
}

// 画素側。開始位置で1.0、終了位置で最低アルファになる。
// 軸フェードが無い場合は curve に負が入っているので、必ず 1.0 を返す。
// ここで 0 を返すと、指定していないモデルまで全部消える。
float ResolveAxisFadeAlpha(float4 param)
{
	if (param.y < 0.0f) return 1.0f;
	const float t = saturate(param.x);
	const float fade = pow(1.0f - t, param.y);
	return lerp(saturate(param.z), 1.0f, fade);
}

// ディザ（確率的）透過。アルファに応じて画素を間引く。
//
// 半透明ブレンドへ回すと Trail パス（深度書き込みOFF・裏面カリングOFF）へ
// 移すことになり、ソリッドなモデルでは自分の裏面や奥の物が透けて破綻する。
// さらに Lit は遅延シェーディングなので、そもそもブレンドできない。
//
// 不透明パスのまま画素を間引けば、深度も裏面カリングも通常どおりのままで、
// Lit / Unlit / Cartoon のどれでも、前方・遅延のどちらでも同じように効く。
// このエンジンは TAA が入っているので、間引きの粒は蓄積で滑らかに解ける。
void ApplyAlphaDither(float alpha, float2 screenPos)
{
	if (alpha >= 0.999f) return;

	// 8x8 Bayer。周期が短く分散が良いので、少ないフレーム数で均される。
	const uint2 p = ((uint2)screenPos) & 7u;
	const uint xc = p.x ^ p.y;
	uint b = 0u;
	b = (b << 1) | ((p.y >> 0) & 1u); b = (b << 1) | ((xc >> 0) & 1u);
	b = (b << 1) | ((p.y >> 1) & 1u); b = (b << 1) | ((xc >> 1) & 1u);
	b = (b << 1) | ((p.y >> 2) & 1u); b = (b << 1) | ((xc >> 2) & 1u);

	clip(alpha - (float(b) + 0.5f) / 64.0f);
}

// シースルーの濃さ。プレイヤーより手前・床より上・プレイヤーの周りの円の中だけを薄くする。
//
// 円の大きさはプレイヤーの奥行きで測る。手前の画素はプレイヤーの奥行きの平面へ投影してから
// 中心との距離を見るので、画面上ではプレイヤーを囲む一定の大きさの円になる。
// プレイヤー自身や奥の物は「手前」の条件で外れるので、穴の向こうはそのまま見える。
float ResolveSeeThroughAlpha(float3 worldPos)
{
	const float strength = g_SeeThrough0.w;
	if (strength <= 0.0f) return 1.0f;
	if (worldPos.y < g_SeeThrough1.y) return 1.0f;

	const float3 pv = mul(float4(worldPos, 1.0f), mView).xyz;
	const float3 tv = mul(float4(g_SeeThrough0.xyz, 1.0f), mView).xyz;

	// プレイヤーの少し手前から薄くし始める。境目が硬い平面にならないよう幅を持たせる。
	const float frontMargin = 0.35f;
	const float depthFade = saturate((tv.z - frontMargin - pv.z) / 0.6f);
	if (depthFade <= 0.0f || pv.z <= 0.01f) return 1.0f;

	const float2 lateral = pv.xy * (tv.z / pv.z) - tv.xy;
	const float d = length(lateral) / max(g_SeeThrough1.x, 0.01f);
	const float soft = saturate(g_SeeThrough1.z);
	const float inside = 1.0f - smoothstep(1.0f - soft, 1.0f, d);

	return lerp(1.0f, saturate(g_SeeThrough1.w), inside * depthFade * strength);
}

// シースルー用の間引き。毎フレーム模様をずらし、TAA の蓄積で本当の半透明に近い見た目にする。
//
// 固定の Bayer 模様のままだと、同じ画素が毎フレーム同じように抜けるので TAA でも均されず、
// 透けた部分が網戸のような粗い点々に見えていた。
// Interleaved Gradient Noise は隣り合う画素の値がよく散らばり、位置をずらすと値が一様に変わる。
// ずらし量には毎フレーム変わる TAA のジッター（CurrJitterPixels）を使う（別の定数を増やさずに済む）。
// TAA が無い時はジッターが 0 なので模様は止まるが、Bayer より規則的な縞が目立たない。
float SeeThroughDitherThreshold(float2 screenPos)
{
	const float2 shift = CurrJitterPixels * float2(173.0f, 229.0f);
	const float2 p = floor(screenPos) + shift;
	return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

void ApplySeeThroughDither(float alpha, float2 screenPos)
{
	if (alpha >= 0.999f) return;
	clip(alpha - SeeThroughDitherThreshold(screenPos));
}

// 軸フェードと「透明」指定をまとめて解決し、ディザで間引く。
// 何も指定していなければ alpha は 1 のままなので、ここは素通りする。
void ApplyAxisFade(float4 param, float baseAlpha, float2 screenPos)
{
	if (param.w < -5.0f)
	{
		ApplySeeThroughDither(ResolveSeeThroughAlpha(param.xyz), screenPos);
		return;
	}

	// ガラスは実アルファブレンドで描くので間引かない。濃さは ResolveGlassBlendAlpha で出力する。
	if (param.w > 1.5f) return;

	float a = ResolveAxisFadeAlpha(param);
	// 「透明」指定のときは、ベース画像のアルファもそのまま濃さとして使う。
	if (param.w > 0.5f) a *= saturate(baseAlpha);
	ApplyAlphaDither(a, screenPos);
}

// ガラス（LitGlass パス）かどうか。
bool IsGlassBlendParam(float4 param)
{
	return param.w > 1.5f;
}

float2 ApplyTextureUvTransform(float2 uv, float4 transform, uint flags)
{
	float2 scale = transform.xy;
	if (abs(scale.x) < 1.0e-6f) scale.x = 1.0f;
	if (abs(scale.y) < 1.0e-6f) scale.y = 1.0f;

	float2 offset = transform.zw;
	const uint orientation = flags & 0x3u;
	const bool repeatEnabled = (flags & 0x00000004u) != 0u;
	const uint repeatX = ((flags >> 3u) & 0x7Fu) + 1u;
	const uint repeatY = ((flags >> 10u) & 0x7Fu) + 1u;
	const bool mirrorLeftRight = (flags & 0x00020000u) != 0u;
	const bool mirrorUpDown = (flags & 0x00040000u) != 0u;

	const bool hasRegion = any(abs(scale - float2(1.0f, 1.0f)) > 1.0e-6f) || any(abs(offset) > 1.0e-6f);
	const bool hasOrientation = (orientation != 0u) || mirrorLeftRight || mirrorUpDown;
	if (repeatEnabled)
	{
		// VS/MSでfracすると三角形頂点間のUV補間が壊れるため、連続UVのまま倍率だけ掛ける。
		// s0のWrap samplerとPS側のDetail/POM UV解決に任せることで継ぎ目を保つ。
		uv *= float2((float)repeatX, (float)repeatY);
	}
	else if (hasRegion || hasOrientation)
	{
		// 0..1 の貼り付けセル内で完結させる。
		// 90度回転も sincos を使わずUV入れ替えにすることで、画像がセル外に出て消える問題を防ぐ。
		uv = saturate(uv);
	}

	if (hasOrientation)
	{
		// 先に「見た目上」の左右/上下反転を適用してから、画面上の回転方向へ変換する。
		float2 p = uv;
		if (mirrorLeftRight) p.x = 1.0f - p.x;
		if (mirrorUpDown)    p.y = 1.0f - p.y;

		if (orientation == 1u)
		{
			// 画面上で時計回り。
			uv = float2(p.y, 1.0f - p.x);
		}
		else if (orientation == 2u)
		{
			uv = float2(1.0f - p.x, 1.0f - p.y);
		}
		else if (orientation == 3u)
		{
			// 画面上で反時計回り。
			uv = float2(1.0f - p.y, p.x);
		}
		else
		{
			uv = p;
		}
	}

	return uv * scale + offset;
}

cbuffer DrawCB : register(b1)
{
	uint g_ObjectBaseIndex;
	uint g_SkinJointOffset;      // スキニング行列の開始オフセット。
	uint g_MeshletDispatchBase;  // 分割Dispatch時のmeshlet開始番号。通常描画では0。
	uint g_InstanceDispatchBase; // 分割Dispatch時のinstance開始番号。通常描画では0。
	uint g_MeshletDispatchCount; // 今回のDispatchで扱うmeshlet数。増幅シェーダーが端数グループの範囲外判定に使う。
}

float2 SafeNormalize2(float2 v, float2 fallback)
{
	float lenSq = dot(v, v);
	return (lenSq > 1.0e-12f) ? v * rsqrt(lenSq) : fallback;
}

float3 SafeNormalize3(float3 v, float3 fallback)
{
	float lenSq = dot(v, v);
	return (lenSq > 1.0e-12f) ? v * rsqrt(lenSq) : fallback;
}

float3 SafeNormalize3(float3 v)
{
	return SafeNormalize3(v, float3(0.0f, 1.0f, 0.0f));
}

float2 SafeNormalize2(float2 v)
{
	return SafeNormalize2(v, float2(1.0f, 0.0f));
}

float2 GetMeshDeformDirectionXZ(ObjectData obj)
{
	float2 dir = float2(obj.meshDeform2.x, obj.meshDeform2.z);
	return SafeNormalize2(dir, float2(1.0f, 0.0f));
}

float2 RotateMeshDeformDirection(float2 dir, float angle)
{
	float s = sin(angle);
	float c = cos(angle);
	return SafeNormalize2(float2(dir.x * c - dir.y * s, dir.x * s + dir.y * c), float2(1.0f, 0.0f));
}

float2 ClampMeshDeformSlope(float2 slope, float maxSlope)
{
	float lenSq = dot(slope, slope);
	float maxSq = maxSlope * maxSlope;
	return (lenSq > maxSq) ? slope * rsqrt(lenSq) * maxSlope : slope;
}

void AccumulateMeshWave(
	inout float height,
	inout float2 slope,
	inout float2 horizontal,
	float3 localPos,
	float2 dir,
	float amplitude,
	float frequency,
	float speed,
	float timeValue,
	float phaseOffset,
	float horizontalStrength)
{
	float phase = dot(localPos.xz, dir) * frequency + timeValue * speed + phaseOffset;
	phase = clamp(phase, -100000.0f, 100000.0f);
	float s = sin(phase);
	float c = cos(phase);
	height += s * amplitude;
	slope += dir * (c * amplitude * frequency);
	horizontal += dir * (c * amplitude * horizontalStrength);
}

void ComputeMeshDeformWaveData(
	float3 localPos,
	ObjectData obj,
	bool previousFrame,
	out float height,
	out float2 slope,
	out float2 horizontal)
{
	float2 dir0 = GetMeshDeformDirectionXZ(obj);
	float timeValue = previousFrame ? obj.meshDeform1.z : obj.meshDeform1.y;
	float amplitude = clamp(obj.meshDeform0.z, -64.0f, 64.0f);
	float frequency = clamp(abs(obj.meshDeform0.w), 0.0001f, 256.0f);
	float speed = clamp(obj.meshDeform1.x, -256.0f, 256.0f);
	float phaseOffset = obj.meshDeform1.w;

	height = 0.0f;
	slope = float2(0.0f, 0.0f);
	horizontal = float2(0.0f, 0.0f);

	// 1本のsin波だけだと人工的に見えるため、方向・周波数・速度の違う波を重ねる。
	// 振幅の合計をおおむね1に収め、反射が白飛びしないよう傾きは後段で制限する。
	float2 dir1 = RotateMeshDeformDirection(dir0, 1.12f);
	float2 dir2 = RotateMeshDeformDirection(dir0, -0.74f);
	float2 dir3 = RotateMeshDeformDirection(dir0, 2.37f);

	AccumulateMeshWave(height, slope, horizontal, localPos, dir0, amplitude * 0.44f, frequency * 1.00f, speed * 1.00f, timeValue, phaseOffset, 0.030f);
	AccumulateMeshWave(height, slope, horizontal, localPos, dir1, amplitude * 0.25f, frequency * 1.73f, speed * 1.31f, timeValue, phaseOffset + 1.70f, 0.024f);
	AccumulateMeshWave(height, slope, horizontal, localPos, dir2, amplitude * 0.15f, frequency * 2.41f, speed * 0.82f, timeValue, phaseOffset + 3.10f, 0.018f);
	AccumulateMeshWave(height, slope, horizontal, localPos, dir3, amplitude * 0.07f, frequency * 0.47f, speed * 0.43f, timeValue, phaseOffset + 0.65f, 0.010f);

	// 小さなさざ波を足し、同じ周期の筋が拡大表示で目立つ問題を減らす。
	// 振幅は小さくし、メッシュ形状よりも法線と反射の変化を優先する。
	float2 rippleA = RotateMeshDeformDirection(dir0, -2.08f);
	float2 rippleB = RotateMeshDeformDirection(dir0, 0.38f);
	AccumulateMeshWave(height, slope, horizontal, localPos, rippleA, amplitude * 0.055f, frequency * 4.85f, speed * 1.92f, timeValue, phaseOffset + 4.42f, 0.006f);
	AccumulateMeshWave(height, slope, horizontal, localPos, rippleB, amplitude * 0.035f, frequency * 7.20f, speed * 1.47f, timeValue, phaseOffset + 5.31f, 0.004f);

	slope = ClampMeshDeformSlope(slope, 0.42f);
}

float ComputeMeshDeformWave(float3 localPos, ObjectData obj, bool previousFrame)
{
	float height;
	float2 slope;
	float2 horizontal;
	ComputeMeshDeformWaveData(localPos, obj, previousFrame, height, slope, horizontal);
	return height;
}

float MeshDeformAxisCoord(float3 p, uint axis)
{
	return (axis == 0u) ? p.x : ((axis == 1u) ? p.y : p.z);
}

float2 MeshDeformPlaneCoord(float3 p, uint axis)
{
	if (axis == 0u) return p.yz;
	if (axis == 2u) return p.xy;
	return p.xz;
}

void AddMeshDeformPlaneOffset(inout float3 p, uint axis, float2 offset)
{
	if (axis == 0u)
	{
		p.yz += offset;
	}
	else if (axis == 2u)
	{
		p.xy += offset;
	}
	else
	{
		p.xz += offset;
	}
}

void AddMeshDeformAxisOffset(inout float3 p, uint axis, float offset)
{
	if (axis == 0u)
	{
		p.x += offset;
	}
	else if (axis == 2u)
	{
		p.z += offset;
	}
	else
	{
		p.y += offset;
	}
}

// 根元の座標を指定して風の根元マスクを作る（草は株ごとの根元を使う）。
// invExtent: 1 / 揺れの基準の高さ。
float ComputeMeshWindMaskWithRoot(float3 localPos, ObjectData obj, uint axis, float rootCoord, float invExtent)
{
	float coord = MeshDeformAxisCoord(localPos, axis);
	float normalizedDistance = abs(coord - rootCoord) * max(invExtent, 1.0e-5f);

	// 木の葉メッシュでは「選択した葉パーツの根元側」も葉なので、完全停止すると不自然になる。
	// rootPinRatio で幹に近いごく一部だけを固定し、その外側には baseInfluence の最低揺れを残す。
	float rootPinRatio = saturate(obj.meshDeform4.y);
	float baseInfluence = saturate(obj.meshDeform4.x);
	if (rootPinRatio > 0.0f && normalizedDistance <= rootPinRatio)
	{
		return 0.0f;
	}

	float unpinnedDistance = saturate((normalizedDistance - rootPinRatio) / max(1.0f - rootPinRatio, 1.0e-5f));
	float shaped = pow(unpinnedDistance, max(obj.meshDeform3.w, 0.05f));
	return lerp(baseInfluence, 1.0f, shaped);
}

float ComputeMeshWindMask(float3 localPos, ObjectData obj, uint axis)
{
	return ComputeMeshWindMaskWithRoot(localPos, obj, axis, obj.meshDeform3.y, obj.meshDeform3.z);
}

float2 ComputeMeshWindBend(float3 localPos, ObjectData obj, bool previousFrame, uint axis)
{
	float2 dir0 = GetMeshDeformDirectionXZ(obj);
	float2 side = SafeNormalize2(float2(-dir0.y, dir0.x), float2(0.0f, 1.0f));
	float2 plane = MeshDeformPlaneCoord(localPos, axis);
	float timeValue = previousFrame ? obj.meshDeform1.z : obj.meshDeform1.y;
	float amplitude = clamp(obj.meshDeform0.z * obj.meshDeform2.y, -64.0f, 64.0f);
	float frequency = clamp(abs(obj.meshDeform0.w), 0.0001f, 256.0f);
	float speed = clamp(obj.meshDeform1.x, -256.0f, 256.0f);
	float phaseOffset = obj.meshDeform1.w;

	float2 dir1 = RotateMeshDeformDirection(dir0, 1.43f);
	float2 dir2 = RotateMeshDeformDirection(dir0, -0.81f);

	float phase0 = dot(plane, dir0) * frequency + timeValue * speed + phaseOffset;
	float phase1 = dot(plane, dir1) * frequency * 1.74f + timeValue * speed * 1.33f + phaseOffset + 1.91f;
	float phase2 = dot(plane, dir2) * frequency * 0.53f + timeValue * speed * 0.71f + phaseOffset + 0.57f;
	float phase3 = dot(plane, side) * frequency * 1.21f + timeValue * speed * 1.67f + phaseOffset + 2.41f;
	phase0 = clamp(phase0, -100000.0f, 100000.0f);
	phase1 = clamp(phase1, -100000.0f, 100000.0f);
	phase2 = clamp(phase2, -100000.0f, 100000.0f);
	phase3 = clamp(phase3, -100000.0f, 100000.0f);

	float vectorBlend = saturate(obj.meshDeform4.z);
	float primary = sin(phase0) * amplitude * lerp(1.0f, 0.86f, vectorBlend);
	float gust = sin(phase1) * amplitude * lerp(0.28f, 0.38f, vectorBlend);
	float diagonalFlutter = sin(phase2) * amplitude * lerp(0.10f, 0.28f, vectorBlend);
	float sideFlutter = sin(phase3) * amplitude * lerp(0.16f, 0.48f, vectorBlend);

	// 主風方向だけに倒すと、風方向とカメラ方向が重なった時に止まって見える。
	// 横揺れとローカル位置ベクトル由来の揺れを混ぜ、どの方向から見ても葉/草の変化が残るようにする。
	return dir0 * (primary + gust) + dir1 * diagonalFlutter + side * sideFlutter;
}

float ComputeMeshWindLift(float3 localPos, ObjectData obj, bool previousFrame, uint axis)
{
	float2 dir0 = GetMeshDeformDirectionXZ(obj);
	float2 side = SafeNormalize2(float2(-dir0.y, dir0.x), float2(0.0f, 1.0f));
	float2 plane = MeshDeformPlaneCoord(localPos, axis);
	float timeValue = previousFrame ? obj.meshDeform1.z : obj.meshDeform1.y;
	float amplitude = clamp(obj.meshDeform0.z * obj.meshDeform2.y, -64.0f, 64.0f);
	float frequency = clamp(abs(obj.meshDeform0.w), 0.0001f, 256.0f);
	float speed = clamp(obj.meshDeform1.x, -256.0f, 256.0f);
	float phaseOffset = obj.meshDeform1.w;

	float phase0 = dot(plane, side) * frequency * 1.17f + timeValue * speed * 1.12f + phaseOffset + 0.83f;
	float phase1 = dot(plane, dir0) * frequency * 0.69f + timeValue * speed * 0.76f + phaseOffset + 2.62f;
	phase0 = clamp(phase0, -100000.0f, 100000.0f);
	phase1 = clamp(phase1, -100000.0f, 100000.0f);
	float vectorBlend = saturate(obj.meshDeform4.z);
	return sin(phase0) * amplitude * lerp(0.05f, 0.13f, vectorBlend)
		+ sin(phase1) * amplitude * lerp(0.03f, 0.07f, vectorBlend);
}

// mode 5: 草専用の風（cmp_GrassField）。
// ・突風の帯：風下へ流れる強い風（波長 = 2π / meshDeform0.w m）。帯が来た所だけ大きくなびき、草原に風の通り道が見える。
// ・そよぎ：草むらごとに位相をずらした振り子の揺れ（約1Hz）。隣どうしが同じ動きにならず、1株ずつ揺れて見える。
//   位相は頂点のワールドXZから作る（1.5m ほどの波長）。同じ株の葉どうしは少しだけずれ、葉ごとのそよぎにもなる。
// ・弧：横へずれた分だけ先を下げ、葉が伸びて見えないようにする。
// 頂点のXZはワールド座標のまま作ってある（草のメッシュは高さだけ平行移動で描く）前提。
// meshDeform0: z=振幅（先端の横ずれの基準, m）, w=突風の帯の細かさ（rad/m）
// meshDeform1: x=揺れの速さ, y/z=今回/前回の時間（Velocity パスは前回の時間で前の位置を作る）
// meshDeform2: xz=風向き, w=カメラのすぐ近くの草を縮める半径（m, 0で無効）
// meshDeform4: z=突風の帯の強さ, w=いつも風下へなびく量（振幅に対する割合）。x/y は根元マスク（ComputeMeshWindMask）。
// rootCoord: 根元の座標（風の高さ軸方向）。株ごとの根元が分かる時はそれを、分からない時はメッシュの一番低い所を渡す。
float3 ApplyGrassWindPositionWithRoot(float3 localPos, ObjectData obj, bool previousFrame, uint axis, float rootCoord, float invExtent)
{
	float mask = ComputeMeshWindMaskWithRoot(localPos, obj, axis, rootCoord, invExtent);
	if (mask <= 0.0f)
	{
		return localPos;
	}

	// カメラのすぐ前の草は、画面いっぱいに大きく映って視界をふさぎ、何枚も重なって描かれるので重い。
	// カメラから（水平に）近い草ほど根元へ縮め、半径の 1/3 より内側では面積0にして描かせない。
	float fadeRadius = obj.meshDeform2.w;
	if (fadeRadius > 0.0f)
	{
		float camDist = length(localPos.xz - CamPos.xz);
		float keep = smoothstep(fadeRadius * 0.33f, fadeRadius, camDist);
		float rootY = rootCoord;
		localPos.y = rootY + (localPos.y - rootY) * keep;
		mask *= keep;
		if (keep <= 0.0f)
		{
			return localPos;
		}
	}

	float2 dir = GetMeshDeformDirectionXZ(obj);
	float2 side = float2(-dir.y, dir.x);
	float2 p = MeshDeformPlaneCoord(localPos, axis);
	float t = previousFrame ? obj.meshDeform1.z : obj.meshDeform1.y;
	float amplitude = clamp(obj.meshDeform0.z * obj.meshDeform2.y, -64.0f, 64.0f);
	float k = clamp(abs(obj.meshDeform0.w), 0.0001f, 256.0f);
	float speed = clamp(obj.meshDeform1.x, -256.0f, 256.0f);
	float along = dot(p, dir);
	float across = dot(p, side);

	// 突風の帯（0..1）。波面を横にゆがませ、もう1本重ねて規則的な縞に見えないようにする。
	float warp = sin(across * k * 0.37f + t * 0.13f) * 1.6f + sin(across * k * 0.83f - t * 0.09f + 1.3f) * 0.7f;
	float g0 = sin(clamp(along * k - t * speed * 1.2f + warp, -100000.0f, 100000.0f));
	float g1 = sin(clamp(along * k * 1.9f + across * k * 0.6f - t * speed * 2.1f + 2.1f, -100000.0f, 100000.0f));
	float gust = saturate(0.40f + 0.42f * g0 + 0.22f * g1);
	gust = gust * gust * (3.0f - 2.0f * gust);
	float gustAmount = gust * max(obj.meshDeform4.z, 0.0f);

	// 草むらごとの位相。
	float ph = sin(p.x * 3.7f + p.y * 1.3f) * 1.3f + sin(p.y * 4.4f - p.x * 1.9f) * 1.3f + (p.x * 1.7f + p.y * 2.3f);
	// 振り子の揺れ。風下へ少しずつ遅れて伝わる（along の項）ので、揺れの波が草原を流れて見える。
	float w = 3.0f * speed;
	float sw0 = sin(clamp(t * w + ph - along * 1.1f, -100000.0f, 100000.0f));
	float sw1 = sin(clamp(t * w * 1.63f + ph * 1.37f + 1.1f, -100000.0f, 100000.0f));
	float sw2 = sin(clamp(t * w * 1.21f - ph * 0.83f + 2.4f, -100000.0f, 100000.0f));
	float sway = sw0 * 0.7f + sw1 * 0.3f;

	float lean = max(obj.meshDeform4.w, 0.0f) + gustAmount * 1.25f;
	float swayAmp = 0.40f + 0.55f * gustAmount;
	float2 bend = dir * amplitude * (lean + swayAmp * sway)
		+ side * amplitude * (0.22f + 0.25f * gustAmount) * sw2;
	bend *= mask;

	// 長さを保つ：根元からの高さ h の点が横へ d ずれたら、おおよそ d^2 / 2h だけ下げる。
	float hAbove = max(MeshDeformAxisCoord(localPos, axis) - rootCoord, 0.0f);
	float drop = min(dot(bend, bend) / max(2.0f * hAbove, 0.05f), hAbove * 0.5f);

	AddMeshDeformPlaneOffset(localPos, axis, bend);
	AddMeshDeformAxisOffset(localPos, axis, -drop);
	return localPos;
}

float3 ApplyGrassWindPosition(float3 localPos, ObjectData obj, bool previousFrame, uint axis)
{
	return ApplyGrassWindPositionWithRoot(localPos, obj, previousFrame, axis, obj.meshDeform3.y, obj.meshDeform3.z);
}

float3 ApplyMeshDeformPosition(float3 localPos, ObjectData obj, bool previousFrame)
{
	if (obj.meshDeform0.x < 0.5f)
	{
		return localPos;
	}

	uint mode = (uint)(obj.meshDeform0.y + 0.5f);
	float height = 0.0f;
	float2 slope = float2(0.0f, 0.0f);
	float2 horizontal = float2(0.0f, 0.0f);

	// Wind-only grass/foliage does not need the expensive multi-wave calculation.
	// Running both wave and wind math on grass multiplied the vertex shader cost and could
	// freeze only at certain view directions/timings when many vertices became visible.
	if (mode == 2u || mode == 3u)
	{
		ComputeMeshDeformWaveData(localPos, obj, previousFrame, height, slope, horizontal);
	}

	uint windAxis = (uint)clamp((int)(obj.meshDeform3.x + 0.5f), 0, 2);

	if (mode == 1u)
	{
		float heightMask = ComputeMeshWindMask(localPos, obj, windAxis);
		float2 bend = ComputeMeshWindBend(localPos, obj, previousFrame, windAxis) * heightMask;
		float lift = ComputeMeshWindLift(localPos, obj, previousFrame, windAxis) * heightMask;
		AddMeshDeformPlaneOffset(localPos, windAxis, bend);
		AddMeshDeformAxisOffset(localPos, windAxis, lift);
	}
	else if (mode == 2u)
	{
		localPos.y += height;
		localPos.xz += horizontal;
	}
	else if (mode == 5u)
	{
		localPos = ApplyGrassWindPosition(localPos, obj, previousFrame, windAxis);
	}
	else if (mode == 3u)
	{
		float heightMask = ComputeMeshWindMask(localPos, obj, windAxis);
		float2 bend = ComputeMeshWindBend(localPos, obj, previousFrame, windAxis) * heightMask * 0.70f;
		float lift = ComputeMeshWindLift(localPos, obj, previousFrame, windAxis) * heightMask * 0.45f;
		AddMeshDeformPlaneOffset(localPos, windAxis, bend);
		AddMeshDeformAxisOffset(localPos, windAxis, lift);
		localPos.y += height * 0.65f;
		localPos.xz += horizontal;
	}

	return localPos;
}

// ---- 草（cmp_GrassField）の株ごとの情報 ----
// 草のメッシュはスキンを使わないので、SimpleVertex の boneWeight / boneIndex に株ごとの値を入れてある。
//   boneWeight    : x = ランク(0..1。区画の中で草むらをランダムに並べた順。小さいほど遠くでも残る)
//                   y/z/w = 根元の位置（区画ローカル。x/z はワールドと同じ）
//   boneIndex.xyz : asfloat で「前のフレームの位置 - 今の位置」。プレイヤーに押されて CPU で曲げた分の動きで、
//                   Velocity パスだけが使う（FSR3 / フレーム生成へ踏まれた草の動きを伝え、残像を消す）。
// meshDeform1.w（mode 5 + 株情報ありのときだけ）: 1 / 揺れの基準の高さ（草むらの一番高いくらい）。
// meshDeform5（mode 5 のときだけ。x は水面キラキラを無効のままにするため 0）:
//   y = 草を全部描く距離 d0（m）。0 なら株ごとの情報を持たない古いメッシュとして扱う。
//   z = 遠くで残す草むらの割合の下限, w = 間引いた分だけ草むらを太らせる倍率の上限
bool IsGrassClumpMesh(ObjectData obj)
{
	return obj.isSkinned == 0u && obj.meshDeform0.x >= 0.5f &&
		(uint)(obj.meshDeform0.y + 0.5f) == 5u && obj.meshDeform5.y > 0.0f;
}

// 距離による草むらの間引き（連続 LOD）。
// 画面上の草むらの密度がおおよそ一定になるよう、d0 より遠くでは (d0/距離)^2 の割合だけ残す。
// ランクが残す割合を超えた草むらは根元へ縮めて消し、残った草むらは間引いた分だけ横へ太らせる。
// 縮み方・太り方は距離に対してなめらかなので、区画の LOD を切り替えても草が「ポン」と出入りせず、
// FSR3 の履歴に急な変化（残像・ちらつきの元）を作らない。
float3 ApplyGrassClumpLod(float3 localPos, float4 clump, ObjectData obj)
{
	float d0 = obj.meshDeform5.y;
	float3 root = clump.yzw;
	float3 rootWorld = mul(float4(root, 1.0f), obj.world).xyz;
	float dist = max(length(rootWorld - CamPos), 1.0e-3f);
	float minKeep = clamp(obj.meshDeform5.z, 0.01f, 1.0f);
	float keep = clamp((d0 * d0) / (dist * dist), minKeep, 1.0f);
	if (keep >= 0.9999f)
	{
		return localPos; // 全部描く距離の内側は一切手を加えない（密度・形そのまま）
	}
	// rank < keep の株はそのまま、keep ～ keep*1.35 の株だけをなめらかに縮める。
	float band = max(keep * 0.35f, 1.0e-4f);
	float fade = saturate((keep + band - clump.x) / band);
	float widen = min(rsqrt(keep), max(obj.meshDeform5.w, 1.0f));
	float3 offset = localPos - root;
	offset.xz *= widen;
	return root + offset * fade;
}

float3 GrassPrevFrameOffset(uint4 packed)
{
	float3 o = float3(asfloat(packed.x), asfloat(packed.y), asfloat(packed.z));
	// NaN / 異常値は 0 に。
	if (!(abs(o.x) < 16.0f) || !(abs(o.y) < 16.0f) || !(abs(o.z) < 16.0f)) o = float3(0.0f, 0.0f, 0.0f);
	return o;
}

// 株ごとの情報を使える頂点段向けの ApplyMeshDeformPosition。
// 草（mode 5 + 株情報あり）なら、間引き（allowLod 時）→ 株ごとの根元で風、それ以外は従来どおり。
// allowLod: CamPos がメインカメラの位置であるパス（Lit / Velocity / Unlit / Cartoon）だけ true。影のパスは false。
float3 ApplyMeshDeformPositionWithClump(float3 localPos, float4 clump, ObjectData obj, bool previousFrame, bool allowLod)
{
	if (!IsGrassClumpMesh(obj))
	{
		return ApplyMeshDeformPosition(localPos, obj, previousFrame);
	}
	if (allowLod)
	{
		localPos = ApplyGrassClumpLod(localPos, clump, obj);
		// 間引きで根元へ縮め切った株（面積0）は、風の計算をしても見えないので省く。
		// 株の頂点はすべて同じ根元の点になるので、三角形は面積0のまま捨てられる。
		if (all(localPos == clump.yzw))
		{
			return localPos;
		}
	}
	uint windAxis = (uint)clamp((int)(obj.meshDeform3.x + 0.5f), 0, 2);
	// 揺れの基準の高さは草全体で共通の値（meshDeform1.w = 1/基準の高さ）。区画の高さ範囲（起伏で変わる）に左右されない。
	float invExtent = (obj.meshDeform1.w > 0.0f) ? obj.meshDeform1.w : obj.meshDeform3.z;
	return ApplyGrassWindPositionWithRoot(localPos, obj, previousFrame, windAxis, MeshDeformAxisCoord(clump.yzw, windAxis), invExtent);
}

float3 ApplyMeshDeformNormal(float3 localNormal, float3 localPosBeforeDeform, ObjectData obj, bool previousFrame)
{
	if (obj.meshDeform0.x < 0.5f)
	{
		return localNormal;
	}

	uint mode = (uint)(obj.meshDeform0.y + 0.5f);
	if (mode != 2u && mode != 3u)
	{
		return localNormal;
	}

	float height;
	float2 slope;
	float2 horizontal;
	ComputeMeshDeformWaveData(localPosBeforeDeform, obj, previousFrame, height, slope, horizontal);

	float normalStrength = saturate(obj.meshDeform2.w);
	slope = ClampMeshDeformSlope(slope * normalStrength * 0.86f, 0.38f);

	float3 waveNormal = SafeNormalize3(float3(-slope.x, 1.0f, -slope.y), float3(0.0f, 1.0f, 0.0f));

	// 反射が弱くなり過ぎないよう、波モードでは法線変化をしっかり反映する。
	// 完全置換はせず、上向き面だけ強めに混ぜるのでモデルを拡大しても破綻しにくい。
	float upFacing = saturate(abs(localNormal.y));
	float blend = saturate(upFacing * (0.10f + normalStrength * 0.62f));
	return SafeNormalize3(lerp(localNormal, waveNormal, blend), waveNormal);
}


// mode 4: ワールド空間の球体モーフ。
// モデルが複数Part/Nodeに分かれていても、全頂点を同じ球中心へ収束させるため
// local deform後、world行列適用後に処理する。
bool IsSphereMorphEnabled(ObjectData obj)
{
	return obj.meshDeform0.x >= 0.5f && (uint)(obj.meshDeform0.y + 0.5f) == 4u;
}

float3 ApplySphereMorphWorldPosition(float3 worldPos, ObjectData obj)
{
	if (!IsSphereMorphEnabled(obj)) return worldPos;

	float amount = saturate(obj.meshDeform0.z);
	float radius = max(abs(obj.meshDeform0.w), 0.0001f);
	float3 center = obj.meshDeform1.xyz;
	float3 radial = worldPos - center;
	float3 direction = SafeNormalize3(radial, float3(0.0f, 1.0f, 0.0f));
	float3 spherePos = center + direction * radius;
	return lerp(worldPos, spherePos, amount);
}

float3 ApplySphereMorphWorldNormal(float3 worldNormal, float3 morphedWorldPos, ObjectData obj)
{
	if (!IsSphereMorphEnabled(obj)) return worldNormal;

	float amount = saturate(obj.meshDeform0.z);
	float3 radialNormal = SafeNormalize3(morphedWorldPos - obj.meshDeform1.xyz, float3(0.0f, 1.0f, 0.0f));
	return SafeNormalize3(lerp(worldNormal, radialNormal, amount), radialNormal);
}


// ライト情報。
struct PointLight
{
	float3 position;
	float range;
	float3 color;
	float intensity;
	float shadowStrength;
	float shadowBias;
	int shadowMapIndex;
	float shadowNear;
	float3 direction;
	float spotOuterCos;
	float spotInnerCos;
	float spotFalloff;
	int lightType;
	float shadowNormalBias;
	float shadowSoftness;
	float dangerReadabilityStrength;
	float shadowReadabilityStrength;
	float pointPadding0;
	float3 shadowReadabilityColor;
	float pointPadding1;
};

struct LocalEnvironmentZone
{
	float3 position;
	float range;
	float3 color;
	float strength;
	float3 direction;
	float spotOuterCos;
	float spotInnerCos;
	float spotFalloff;
	int shape;
	float edgeEmphasis;
	float hazeStrength;
	float hazeScale;
	float hazeSpeed;
	float boundaryWidth;
	float3 shapeParams;
	float edgeSoftness;
	float4 worldToLocalX;
	float4 worldToLocalY;
	float4 worldToLocalZ;
};

float ComputeSpotAttenuation(PointLight light, float3 worldPos)
{
	if (light.lightType != 1 || light.range < 0.0f)
		return 1.0f;
	float3 fromLight = worldPos - light.position;
	float lenSq = dot(fromLight, fromLight);
	if (lenSq <= 1.0e-8f)
		return 1.0f;
	float coneDot = dot(normalize(fromLight), normalize(light.direction));
	float width = max(light.spotInnerCos - light.spotOuterCos, 1.0e-4f);
	float cone = saturate((coneDot - light.spotOuterCos) / width);
	cone = cone * cone * (3.0f - 2.0f * cone);
	return pow(max(cone, 1.0e-4f), max(light.spotFalloff, 0.15f));
}

float3 TransformZoneWorldToLocal(LocalEnvironmentZone zone, float3 worldPos)
{
	float4 p = float4(worldPos, 1.0f);
	return float3(
		dot(p, zone.worldToLocalX),
		dot(p, zone.worldToLocalY),
		dot(p, zone.worldToLocalZ));
}

float ComputeZoneNormalizedDistance(LocalEnvironmentZone zone, float3 worldPos)
{
	float radius = max(zone.range, 1.0e-4f);

	// shape: 0=Sphere, 1=Cone, 2=Box, 3=Cylinder.
	if (zone.shape == 2)
	{
		float3 local = abs(TransformZoneWorldToLocal(zone, worldPos));
		float3 extents = max(zone.shapeParams, float3(1.0e-4f, 1.0e-4f, 1.0e-4f));
		return max(local.x / extents.x, max(local.y / extents.y, local.z / extents.z));
	}

	if (zone.shape == 3)
	{
		float3 local = TransformZoneWorldToLocal(zone, worldPos);
		float cylinderRadius = max(zone.shapeParams.x, 1.0e-4f);
		float cylinderHalfHeight = max(zone.shapeParams.y, 1.0e-4f);
		float radial = length(local.xz) / cylinderRadius;
		float vertical = abs(local.y) / cylinderHalfHeight;
		return max(radial, vertical);
	}

	if (zone.shape == 0)
	{
		float3 local = TransformZoneWorldToLocal(zone, worldPos);
		return length(local) / max(zone.shapeParams.x, 1.0e-4f);
	}

	float3 fromZone = worldPos - zone.position;
	float radialDistance = length(fromZone) / radius;
	if (dot(fromZone, fromZone) <= 1.0e-8f)
		return 0.0f;

	float coneDot = dot(normalize(fromZone), normalize(zone.direction));
	float angularDistance = (1.0f - coneDot) / max(1.0f - zone.spotOuterCos, 1.0e-4f);
	return max(radialDistance, angularDistance);
}

float ComputeZoneFill(float normalizedDistance, float edgeSoftness)
{
	float softness = clamp(edgeSoftness, 0.0f, 0.45f);
	if (softness <= 1.0e-4f)
		return (normalizedDistance <= 1.0f) ? 1.0f : 0.0f;

	// Zone内部は一定濃度。外周のごく細い帯だけを切り替える。
	return 1.0f - smoothstep(1.0f - softness, 1.0f, normalizedDistance);
}

float ComputeZoneBoundaryOutlineMask(float normalizedDistance, float boundaryWidth)
{
	// Hazeの幅をそのまま塗り潰しに使わず、判定境界の内側へ細い線だけを作る。
	// fwidthで最低限の画面上の太さを確保し、遠距離でも1px未満へ消えにくくする。
	float requestedWidth = clamp(boundaryWidth, 0.01f, 0.45f);
	float lineWidth = clamp(requestedWidth * 0.42f, 0.012f, 0.075f);
	float aa = max(fwidth(normalizedDistance) * 1.35f, 0.0015f);
	float inner = max(0.0f, 1.0f - lineWidth);
	float enterWidth = max(lineWidth * 0.22f, aa);
	float exitWidth = max(lineWidth * 0.18f, aa);
	float enter = smoothstep(inner, min(inner + enterWidth, 0.998f), normalizedDistance);
	float leave = 1.0f - smoothstep(max(inner + enterWidth, 1.0f - exitWidth), 1.0f, normalizedDistance);
	return saturate(enter * leave);
}

// C++ 側 StandardShader.h の kMaxLights と必ず同じ値にする。
static const int MaxLights = 32;
// タイルごとのライトのビットマスク。C++ 側 kLightTileCountX / Y と同じ値にする。
static const uint LightTileCountX = 32;
static const uint LightTileCountY = 18;
static const int MaxLocalEnvironmentZones = 32;
static const int CascadeCount = 4;
// 主平行光以外のDirectional Lightが落とす影の本数。
// g_shadowMap の CascadeCount 番以降のスライスを1本につき1枚使う。
static const int MaxExtraDirectionalShadows = 2;
cbuffer LightCB : register(b2)
{
	PointLight gLights[MaxLights];
	uint4 gLightTileMasks[LightTileCountX * LightTileCountY / 4];
	uint4 gLightTileParams;
	int gLightCount;
	float3 gAmbientColor;

	float4x4 gLightViewProj[CascadeCount];
	float2 gShadowMapSize;
	float gShadowBias;
	float gShadowStrength;

	float gShadowSoftness;
	float gEmissiveStrength;
	float gShadowDistance;
	float gCascadeLambda;

	float gCascadeFade;
	float gShadowNormalOffset;
	float gShadowPcfRadius;
	float gShadowContactHardening;

	float4 gCascadeSplits;
	float4 gCascadeTexelSize;

	float4 gShadowContactParams;
	float4 gShadowContactParams2;

	float gIblDiffuseStrength;
	float gIblSpecularStrength;
	float gEnvironmentExposure;
	float gPbrMaxReflectionLod;
	float4 gEnvironmentGroundColor;
	float4 gEnvironmentHorizonColor;
	float4 gEnvironmentZenithColor;

	int gUseIblMaps;
	float gSkyboxIntensity;
	float gIblRotationY;
	float gIblPadding;

	float4 gSkySunDirection;
	float4 gSkySunColor;
	float4 gSkyMoonColor;
	float4 gTimeOfDayParams;
	float4 gSkyCloudMotion;

	LocalEnvironmentZone gLocalEnvironmentZones[MaxLocalEnvironmentZones];
	int gLocalEnvironmentZoneCount;
	float3 gLocalEnvironmentZonePadding;
	float4 gPointShadowParams;

	// 追加平行光の影。gLights[].shadowMapIndex が添字になり、
	// 同じ添字で g_shadowMap のスライス CascadeCount + index を指す。
	float4x4 gExtraDirectionalViewProj[MaxExtraDirectionalShadows];
	// x=有効本数, y=1テクセルのワールド長, z/w=予約。
	float4 gExtraDirectionalShadowParams;

	// カスケードごとの平行投影の深度レンジ（ワールド長）。
	// gShadowBias は正規化深度なので、これを掛けるとワールドでの
	// 実バイアス量が出る。C++ 側 LightConstantBuffer と並びを合わせること。
	float4 gCascadeDepthRange;
	// x=ワールド換算での受け側バイアス上限(m)。
	float4 gShadowBiasWorldLimit;

	// 宇宙背景。空を大気の空から深宇宙へ寄せる。
	// x=宇宙へ寄せる量(0で従来の空), y=星雲の濃さ, z=星の密度, w=地平線に残す大気の光。
	float4 gSkySpaceParams;
	float4 gSkySpaceNebulaColorA;
	float4 gSkySpaceNebulaColorB;
	float4 gSkySpaceDeepColor;
	// 宇宙に浮かぶ天体。x=天体の時計（ゲーム内時刻の積算, 時間）, y=量, z=見た目の種類(0..2), w=予約。
	float4 gSkySpaceBodies;
}

// ライトがその場所を実際にどれだけ照らしているか（0..1）。
//
// 幾何減衰 (1 - d/range)^2 だけを見ると Range の半分で 0.25 まで落ちる。
// ゲームプレイ判定のしきい値も影の可読化も 0.5 前後を境にしているため、
// 強いライトの真下でも「照らされていない」扱いになってしまっていた。
// 描画の明るさは intensity * att で決まるので、判定も同じ量で見る。
// Deferred 側 (DeferredShadowSampling.hlsli) と同じ式にしてある。
static const float kGameplayLitIlluminance = 1.0f;

float ComputeLightReach(PointLight light, float attenuation)
{
	const float luma = dot(max(light.color, 0.0f), float3(0.2126f, 0.7152f, 0.0722f));
	const float illuminance = attenuation * max(light.intensity, 0.0f) * max(luma, 1.0e-4f);
	return saturate(illuminance / kGameplayLitIlluminance);
}

// 1テクセル横へずれた時の深度差は tan(入射角) に比例する。
// 光を真横から受ける面（モデルの側面）ではこれが跳ね上がるため、
// 角度に比例しない一定量のバイアスではアクネ（縞・点滅）を消せない。
float ShadowSlopeTan(float ndl)
{
	const float safeNdl = max(ndl, 0.12f);
	return min(sqrt(saturate(1.0f - ndl * ndl)) / safeNdl, 8.0f);
}

// 受け側を法線方向へ逃がす量（ワールド長）。
// 法線方向へ動かすので、深度バイアスと違って影の位置をライト方向へずらさない。
// 「影が物から離れる」問題を戻さずにアクネだけを消せるのはこのため。
float ShadowNormalOffsetWorld(float texelWorld, float ndl)
{
	const float scale = max(gShadowNormalOffset, 0.0f);
	return texelWorld * scale * (1.0f + ShadowSlopeTan(ndl) * 1.9f);
}

// ---- 受け側の深度バイアスのワールド換算上限 ----
//
// gShadowBias は正規化深度で指定されるが、カスケードの平行投影は
// 上流のキャスターを収めるため深度レンジが数百ユニットへ広がっている。
// そのため 0.00045 程度でもワールドでは 0.1m 近いバイアスになり、
// 影がライトの方向へずれて、落とし主のオブジェクトから離れて見えていた。
// Deferred 側 (DeferredShadowSampling.hlsli) と同じ式にしてある。
float CascadeDepthRangeAt(int cascadeIndex)
{
	float4 ranges = gCascadeDepthRange;
	float r = (cascadeIndex == 0) ? ranges.x
			: ((cascadeIndex == 1) ? ranges.y
			: ((cascadeIndex == 2) ? ranges.z : ranges.w));
	return max(r, 1.0e-3f);
}

float CascadeTexelSizeAt(int cascadeIndex)
{
	float4 texels = gCascadeTexelSize;
	float t = (cascadeIndex == 0) ? texels.x
			: ((cascadeIndex == 1) ? texels.y
			: ((cascadeIndex == 2) ? texels.z : texels.w));
	return max(t, 1.0e-5f);
}

float ClampShadowBiasToWorldLimit(float requestedNdcBias, float slope, float ndl, int cascadeIndex)
{
	const float depthRange = CascadeDepthRangeAt(cascadeIndex);
	const float texelWorld = CascadeTexelSizeAt(cascadeIndex);
	const float slopeTan = ShadowSlopeTan(ndl);
	// CBがまだ埋まっていないフレームで 0 が入ると、上限が実質ゼロになって
	// 画面全体にアクネが出る。値が来ていないうちは既定値へ倒す。
	const float limitBase = (gShadowBiasWorldLimit.x > 1.0e-4f) ? gShadowBiasWorldLimit.x : 0.030f;
	const float limitWorld = limitBase * (0.55f + slope * 1.35f)
		+ texelWorld * (1.0f + slopeTan * 1.6f);
	return min(requestedNdcBias, limitWorld / depthRange);
}


// 光を背にした面には、そもそも影は落ちない。
//
// シャドウマップは「光から見た深度」しか持たないので、光と反対を向いた面へも
// 影の形をそのまま塗ってしまう。直接光は N·L で自然に消えるが、
// 影はアンビエントとIBLにも掛かるため、影が届くはずのない壁に影の形が浮き出る。
//
// N·L が0以下なら影を無効化し、そこから滑らかに戻す。
// 急に切り替えると光の当たり始めに硬い線が出るうえ、
// 斜め入射はシャドウバイアスが効きにくくアクネも出やすい。
// しきい値は接触影 (ComputeCombinedContactHit の normalFade) と同じ値にしてある。
// ここを揃えないと、カスケード影と接触影の境目に段差が出る。
float ApplyShadowFacingGate(float visibility, float3 N, float3 L)
{
	const float ndl = dot(normalize(N), L);
	const float facing = saturate((ndl - 0.010f) / 0.18f);
	return lerp(1.0f, visibility, facing);
}

// 主平行光の向きを取り出す。無ければ既定の向きを返す。
float3 MainDirectionalLightDir()
{
	if (gLightCount > 0 && gLights[0].range < 0.0f)
	{
		const float3 p = gLights[0].position;
		return -p * rsqrt(max(dot(p, p), 1.0e-8f));
	}
	return normalize(float3(0.4f, 0.8f, -0.4f));
}

// 太陽影の視認性補助。特に夕方は直射面を暖色、影面を少し寒色へ分離し、
float ComputeEnvironmentIndirectShadowVisibility(float shadowVisibility)
{
	float strength = clamp(gPointShadowParams.w, 0.0f, 1.5f);
	if (strength <= 1.0e-3f)
		return lerp(0.86f, 1.0f, saturate(shadowVisibility));

	float twilight = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float sunHeight = gTimeOfDayParams.y;
	float noon = smoothstep(0.28f, 0.72f, sunHeight) * (1.0f - twilight) * (1.0f - night);

	// Shadow Actionの影は黒を基準にする。正午だけ間接光の回り込みを
	// 実シャドウ内で抑え、画面全体の環境光は変えない。
	float minVisibility = lerp(0.86f, 0.89f, twilight);
	minVisibility = lerp(minVisibility, 0.92f, night);
	float noonDarkness = saturate(strength / 1.10f);
	float noonMinVisibility = lerp(0.68f, 0.58f, noonDarkness);
	minVisibility = lerp(minVisibility, noonMinVisibility, noon);

	// PCFの段階値をそのまま使わず、影内部と境界を滑らかにつなぐ。
	float shapedVisibility = smoothstep(0.08f, 0.92f, saturate(shadowVisibility));
	return lerp(minVisibility, 1.0f, shapedVisibility);
}

// Shadow Action用の最終補正。影を青白く持ち上げず、黒い影の中へ
// ベースカラー由来の明度差だけを残して地形・凹凸を読み取れるようにする。
// gPointShadowParams.w は ApplicationEnvironment から渡される 0..1.5 の強度。
float3 ApplyEnvironmentShadowReadability(float3 sourceColor, float3 baseColor, float shadowVisibility, float ndl, float3 worldPos, float shadowVisibilityWidth)
{
	float readabilityStrength = clamp(gPointShadowParams.w, 0.0f, 1.5f);
	float outlineStrength = clamp(gLocalEnvironmentZonePadding.x, 0.0f, 1.8f);
	float outlineWidth = clamp(gLocalEnvironmentZonePadding.y, 0.5f, 5.0f);
	float outlineDarkness = saturate(gLocalEnvironmentZonePadding.z);

	float3 result = max(sourceColor, 0.0f);
	if (readabilityStrength <= 1.0e-3f && outlineStrength <= 1.0e-3f)
		return result;

	float twilight = saturate(gTimeOfDayParams.z);
	float night = saturate(gTimeOfDayParams.w);
	float sunHeight = gTimeOfDayParams.y;
	float noon = smoothstep(0.28f, 0.72f, sunHeight) * (1.0f - twilight) * (1.0f - night);
	float twilightOrNight = max(twilight, night);
	float occlusion = 1.0f - saturate(shadowVisibility);

	// Keep the existing core-shadow treatment only when Shadow Action readability is active.
	if (readabilityStrength > 1.0e-3f)
	{
		float effective = saturate(readabilityStrength / 1.10f) * saturate(0.90f + twilightOrNight * 0.16f + noon * 0.10f);
		float castStart = lerp(0.08f, 0.045f, noon);
		float castEnd = lerp(0.70f, 0.56f, noon);
		float shadowMask = smoothstep(castStart, castEnd, occlusion);
		shadowMask = shadowMask * shadowMask * (3.0f - 2.0f * shadowMask);

		float3 albedo = max(baseColor, 0.0f);
		float albedoLuma = dot(albedo, float3(0.2126f, 0.7152f, 0.0722f));
		float sourceLuma = dot(result, float3(0.2126f, 0.7152f, 0.0722f));
		float materialDetailFloor = 0.006f + pow(saturate(albedoLuma), 0.85f) * 0.055f;
		float sourceRetention = lerp(0.30f, 0.22f, noon);
		sourceRetention = lerp(sourceRetention, 0.26f, twilightOrNight);
		float targetLuma = max(materialDetailFloor, sourceLuma * sourceRetention);
		float3 blackDetailTarget = float3(targetLuma, targetLuma, targetLuma);
		float3 darkened = min(result, blackDetailTarget);

		float warningApproach = saturate(max(twilight * 0.82f, night));
		float shadowTintMask = shadowMask * smoothstep(0.16f, 0.96f, warningApproach);
		float shadowTintLumaScale = lerp(0.92f, 1.06f, night);
		float3 warningTintColor = lerp(float3(0.26f, 0.33f, 0.62f), float3(0.34f, 0.46f, 0.94f), night);
		float3 warningTintTarget = warningTintColor * (targetLuma * shadowTintLumaScale + materialDetailFloor * 0.18f);
		float tintStrength = saturate(shadowTintMask * effective * lerp(0.16f, 0.42f, night));
		darkened = lerp(darkened, min(blackDetailTarget, warningTintTarget), tintStrength);

		float shadowBlend = saturate(shadowMask * effective * 0.96f);
		shadowBlend = min(shadowBlend, 0.92f);
		result = lerp(result, darkened, shadowBlend);
	}

	// Gameplay border: require an actual screen-space visibility gradient.
	// This prevents uniform PCF values, cascade blending, water, and distant fade from becoming a blue surface.
	if (outlineStrength > 1.0e-3f)
	{
		float visibilityWidth = max(shadowVisibilityWidth, 1.0e-5f);
		float gradientGate = smoothstep(0.0018f, 0.016f, visibilityWidth);
		float widthPixels = lerp(1.35f, 6.00f, saturate((outlineWidth - 0.5f) / 4.5f));
		float bandRadius = max(visibilityWidth * widthPixels, 0.018f);
		float edgeBand = 1.0f - smoothstep(bandRadius * 0.25f, bandRadius, abs(shadowVisibility - 0.50f));
		float transitionGate = smoothstep(0.025f, 0.11f, occlusion) * (1.0f - smoothstep(0.90f, 0.985f, occlusion));

		float viewDepth = mul(float4(worldPos, 1.0f), mView).z;
		float cascadeGuard = 1.0f;
		float guard0 = max(gCascadeFade * 0.85f, max(gCascadeSplits.x * 0.012f, 0.65f));
		float guard1 = max(gCascadeFade * 0.85f, max(gCascadeSplits.y * 0.012f, 0.65f));
		float guard2 = max(gCascadeFade * 0.85f, max(gCascadeSplits.z * 0.012f, 0.65f));
		cascadeGuard *= smoothstep(guard0 * 0.35f, guard0, abs(viewDepth - gCascadeSplits.x));
		cascadeGuard *= smoothstep(guard1 * 0.35f, guard1, abs(viewDepth - gCascadeSplits.y));
		cascadeGuard *= smoothstep(guard2 * 0.35f, guard2, abs(viewDepth - gCascadeSplits.z));

		float distanceGuard = 1.0f;
		if (gShadowDistance > 1.0f)
		{
			distanceGuard = 1.0f - smoothstep(gShadowDistance * 0.72f, gShadowDistance * 0.90f, viewDepth);
		}

		float outlineMask = saturate(edgeBand * gradientGate * transitionGate * cascadeGuard * distanceGuard);
		outlineMask = smoothstep(0.045f, 0.52f, outlineMask);

		// Saturated blue remains readable against orange sunset and strong water/terrain colors.
		float3 dayTint = float3(0.035f, 0.13f, 0.56f);
		float3 sunsetTint = float3(0.045f, 0.30f, 0.98f);
		float3 nightTint = float3(0.06f, 0.34f, 1.00f);
		float sunsetWeight = saturate(twilight * 1.35f + night * 0.22f);
		float3 outlineTint = lerp(dayTint, sunsetTint, sunsetWeight);
		outlineTint = lerp(outlineTint, nightTint, night * 0.55f);

		float sourceLuma = max(dot(result, float3(0.2126f, 0.7152f, 0.0722f)), 0.035f);
		float coreDark = lerp(0.58f, 0.20f, outlineDarkness);
		float tintEnergy = max(0.10f + sunsetWeight * 0.07f, sourceLuma * 0.16f);
		float3 outlineTarget = result * coreDark + outlineTint * tintEnergy;
		float borderBlend = saturate(outlineMask * outlineStrength);
		result = lerp(result, outlineTarget, borderBlend);
	}

	return max(result, 0.0f);
}


float LocalEnvironmentZoneHazeNoise(float3 p)
{
	// 16 Zoneまで通るため、重い3D FBMではなく低コストな3波合成を使う。
	float waveA = sin(dot(p, float3(1.13f, 1.73f, 1.31f)));
	float waveB = sin(dot(p * 1.83f + 4.71f, float3(-1.41f, 1.07f, 1.67f)));
	float waveC = sin(dot(p * 0.61f - 2.39f, float3(1.91f, -1.27f, 0.83f)));
	return saturate(0.50f + waveA * 0.22f + waveB * 0.18f + waveC * 0.10f);
}

float3 ApplyLocalEnvironmentZones(float3 sourceColor, float3 worldPos)
{
	float3 result = max(sourceColor, 0.0f);
	const int count = min(max(gLocalEnvironmentZoneCount, 0), MaxLocalEnvironmentZones);

	[loop]
	for (int i = 0; i < count; ++i)
	{
		LocalEnvironmentZone zone = gLocalEnvironmentZones[i];
		float normalizedDistance = ComputeZoneNormalizedDistance(zone, worldPos);
		if (normalizedDistance > 1.0f) continue;

		float attenuation = ComputeZoneFill(normalizedDistance, zone.edgeSoftness);
		if (attenuation <= 1.0e-5f) continue;

		float boundaryWidth = clamp(zone.boundaryWidth, 0.01f, 0.45f);
		bool radialAura = zone.edgeEmphasis < 0.0f;
		float edgeBand = radialAura ? 0.0f :
			smoothstep(max(0.0f, 1.0f - boundaryWidth), 1.0f, normalizedDistance)
			* attenuation * max(zone.edgeEmphasis, 0.35f);

		float timeSec = gSkyCloudMotion.x * max(zone.hazeSpeed, 0.0f);
		float3 noisePosition = worldPos * max(zone.hazeScale, 0.02f)
			+ float3(timeSec * 0.37f, timeSec * 0.13f, -timeSec * 0.29f);
		float hazeNoise = lerp(0.32f, 1.0f, LocalEnvironmentZoneHazeNoise(noisePosition));
		float hazeAmount = min(max(zone.hazeStrength, 0.0f), 2.0f);
		float boundaryHaze = edgeBand * hazeNoise * hazeAmount;
		float innerHaze = attenuation * lerp(0.65f, 1.0f, hazeNoise) * hazeAmount;

		if (zone.strength >= 0.0f)
		{
			float3 dangerTint = max(zone.color, 0.0f);
			if (radialAura)
			{
				// 花のAuraは加算光で白く塗り潰さず、元の材質色へ薄く色を重ねる。
				// 半径が変わっても色相は固定し、変化するのは透明度だけにする。
				const bool fantasyVeil = zone.edgeEmphasis <= -2.5f;
				const bool coreAura = !fantasyVeil && zone.edgeEmphasis <= -1.5f;

				float profile = 0.0f;
				float3 auraColor = dangerTint / max(max(dangerTint.r, dangerTint.g), max(dangerTint.b, 1.0e-4f));
				if (fantasyVeil)
				{
					float veil = pow(saturate(1.0f - normalizedDistance), 1.18f);
					float ringCoord = (normalizedDistance - 0.44f) / 0.24f;
					float pearlRing = exp2(-ringCoord * ringCoord * 2.1f);
					float drift = 0.92f + 0.08f * sin(
						timeSec * 1.7f + dot(worldPos.xz, float2(0.37f, -0.29f)));
					float shimmerAmount = saturate(zone.hazeStrength);
					float shimmer = lerp(1.0f - shimmerAmount * 0.24f, 1.0f, hazeNoise) * drift;
					profile = saturate(veil * 0.32f + pearlRing * 0.20f) * shimmer;

					// わずかな偏光感。距離ではなく時間だけで色を揺らす。
					float hueWave = 0.5f + 0.5f * sin(timeSec * 0.73f + 1.2f);
					auraColor = lerp(auraColor, auraColor.zxy, 0.10f * hueWave);
				}
				else if (coreAura)
				{
					profile = pow(saturate(1.0f - normalizedDistance), 3.15f);
				}
				else
				{
					float radial = pow(saturate(1.0f - normalizedDistance), 1.70f);
					float halo = pow(saturate(1.0f - normalizedDistance), 0.75f) * 0.08f;
					profile = radial * 0.72f + halo;
				}

				float blendWeight = saturate(zone.strength * profile * (fantasyVeil ? 0.72f : 0.58f));
				float3 chromaScale = lerp(
					float3(1.0f, 1.0f, 1.0f),
					float3(0.86f, 0.86f, 0.86f) + auraColor * 0.18f,
					blendWeight);
				result *= chromaScale;

				// Bloomへ渡す発光はごく小さく制限し、花と地面の色を読み取れるようにする。
				float emission = min(zone.strength * profile * 0.035f, fantasyVeil ? 0.035f : 0.055f);
				result += auraColor * emission;
			}
			else
			{
				// 危険光は範囲内を一定の明るさにし、枠と判定範囲を一致させる。
				result += dangerTint * zone.strength
					* (attenuation * 0.86f + edgeBand * 0.34f + boundaryHaze * 0.24f);
			}
		}
		else
		{
			float shadowStrength = saturate(-zone.strength);
			float darkness = saturate(shadowStrength * attenuation);
			float3 safeTint = saturate(max(zone.color, float3(0.004f, 0.006f, 0.012f)));

			// 影ライトはZone内部を均一に強く暗くする。材質の形だけは残し、青白く発光させない。
			float retain = lerp(0.16f, 0.025f, shadowStrength);
			float3 shadowTarget = result * retain + safeTint * 0.004f;
			result = lerp(result, shadowTarget, darkness);

			// もやは境界の立体感だけに使い、範囲そのものをぼかさない。
			result += safeTint
				* (boundaryHaze * 0.14f + edgeBand * 0.05f)
				* shadowStrength;
		}

		// Safe / DangerのGameplay範囲と完全に同じSDFから、独立した境界アウトラインを描く。
		// edgeEmphasis<0 はGlow/Aura用なので、正値のZoneだけを線表示する。
		if (!radialAura && zone.edgeEmphasis > 1.0e-4f)
		{
			float outlineMask = ComputeZoneBoundaryOutlineMask(normalizedDistance, boundaryWidth);
			float outlineAmount = saturate(outlineMask * zone.edgeEmphasis * 1.15f);
			if (outlineAmount > 1.0e-5f)
			{
				float3 outlineTint;
				if (zone.strength < 0.0f)
				{
					// Safeは通常影のアウトラインと同じ系統の青で統一する。
					outlineTint = float3(0.055f, 0.34f, 1.0f);
				}
				else
				{
					// Dangerは光源色を保ちつつ、暗い赤でも輪郭が読める最低輝度を持たせる。
					outlineTint = max(zone.color, float3(0.92f, 0.12f, 0.035f));
					outlineTint /= max(max(outlineTint.r, outlineTint.g), max(outlineTint.b, 1.0e-4f));
				}

				float sourceLuma = max(dot(result, float3(0.2126f, 0.7152f, 0.0722f)), 0.025f);
				float3 outlineTarget = result * 0.30f + outlineTint * (0.14f + sourceLuma * 0.30f);
				result = lerp(result, outlineTarget, outlineAmount);
			}
		}
	}
	return max(result, 0.0f);
}

//  s
static const int MaxBones = 300;
cbuffer BoneCB : register(b3)
{
	row_major float4x4 g_mBones[MaxBones * 2];
}

// Mesh Shader / VS 共通のスキニング補助。
// BoneCB は root signature の b3 で、通常描画も Mesh Shader も同じ palette を参照する。
// g_SkinJointOffset は互換用に残しているが、現在は CBV を palette 先頭へ差し替える運用なので通常 0。
void ApplySkinningCurrent(
	uint isSkinned,
	uint4 skinIndex,
	float4 skinWeight,
	inout float4 pos,
	inout float3 normal,
	inout float3 tangent)
{
	if (isSkinned == 0u)
		return;

	row_major float4x4 skin = 0;

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		const uint jointIndex = skinIndex[i] + g_SkinJointOffset;
		skin += g_mBones[jointIndex] * skinWeight[i];
	}

	pos = mul(pos, skin);
	normal = mul(normal, (float3x3)skin);
	tangent = mul(tangent, (float3x3)skin);
}

float4 ApplySkinPositionCurrent(
	uint isSkinned,
	float3 localPosition,
	uint4 skinIndex,
	float4 skinWeight)
{
	float4 pos = float4(localPosition, 1.0f);
	if (isSkinned == 0u)
		return pos;

	row_major float4x4 skin = 0;

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		const uint jointIndex = skinIndex[i] + g_SkinJointOffset;
		skin += g_mBones[jointIndex] * skinWeight[i];
	}

	return mul(pos, skin);
}

float4 ApplySkinPositionPrevious(
	uint isSkinned,
	float3 localPosition,
	uint4 skinIndex,
	float4 skinWeight)
{
	float4 pos = float4(localPosition, 1.0f);
	if (isSkinned == 0u)
		return pos;

	row_major float4x4 skin = 0;

	[unroll]
	for (int i = 0; i < 4; ++i)
	{
		const uint jointIndex = skinIndex[i] + (uint)MaxBones + g_SkinJointOffset;
		skin += g_mBones[jointIndex] * skinWeight[i];
	}

	return mul(pos, skin);
}
