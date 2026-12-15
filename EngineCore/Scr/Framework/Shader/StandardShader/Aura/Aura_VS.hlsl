#include "../../inc_ShaderHeader.hlsli"

// モデルの形に沿ったオーラ。
//
// 元モデルと同じ頂点を、法線方向へ少しだけ押し出して描く。
// 押し出した面は本体より必ず手前に来るので、深度テストを通したまま
// 本体の上へ additive で重ねられる。輪郭の太さは画素側の縁取りで決まるため、
// ここでの押し出しは「本体の外側へどれだけはみ出すか」だけを担当する。
//
// スキニング・メッシュ変形・球体モーフは本体の描画と完全に同じ順序で通す。
// ずれると、アニメーション中にオーラだけが取り残される。

struct VSInput
{
	float3 pos : POSITION;
	float3 normal : NORMAL;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	uint4 skinIndex : SKININDEX;
	float4 skinWeight : SKINWEIGHT;
};

struct VSOutput
{
	float4 pos : SV_POSITION;
	float3 worldPos : POSITION;
	float3 normal : NORMAL;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
	nointerpolation float4 aura0 : TEXCOORD2;
	nointerpolation float4 aura1 : TEXCOORD3;
	nointerpolation float4 aura2 : TEXCOORD4;
	nointerpolation float4 aura3 : TEXCOORD5;
};

VSOutput main(VSInput input, uint instanceId : SV_InstanceID)
{
	VSOutput o;

	ObjectData obj = g_ObjectData[g_ObjectBaseIndex + instanceId];

	float4 pos = float4(input.pos, 1.0f);
	float3 nrm = input.normal;

	if (obj.isSkinned != 0)
	{
		row_major float4x4 skin = 0;
		[unroll]
		for (int i = 0; i < 4; ++i)
		{
			uint j = input.skinIndex[i] + g_SkinJointOffset;
			skin += g_mBones[j] * input.skinWeight[i];
		}

		pos = mul(pos, skin);
		nrm = mul(nrm, (float3x3) skin);
	}

	float3 localBeforeDeform = pos.xyz;
	nrm = ApplyMeshDeformNormal(nrm, localBeforeDeform, obj, false);
	pos.xyz = ApplyMeshDeformPosition(localBeforeDeform, obj, false);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);

	float3 worldN = normalize(mul(nrm, (float3x3) obj.world));
	worldN = ApplySphereMorphWorldNormal(worldN, wpos.xyz, obj);

	// 押し出し。遠くのオブジェクトでオーラが1画素未満に潰れないよう、
	// カメラ距離に応じた下限を足す。近くでは指定値がそのまま出る。
	float thickness = max(obj.aura0.y, 0.0f);
	float camDistance = length(CamPos - wpos.xyz);
	float minThickness = camDistance * 0.0016f;
	wpos.xyz += worldN * max(thickness, min(minThickness, thickness * 4.0f + 0.004f));

	o.pos = mul(mul(wpos, mView), mProj);
	o.worldPos = wpos.xyz;
	o.normal = worldN;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float) obj.useTexture;
	o.aura0 = obj.aura0;
	o.aura1 = obj.aura1;
	o.aura2 = obj.aura2;
	o.aura3 = obj.aura3;
	return o;
}
