#include "../../inc_ShaderHeader.hlsli"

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
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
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

	float4 viewPos = mul(wpos, mView);
	float4 clipPos = mul(viewPos, mProj);

	float3 viewN = normalize(mul(worldN, (float3x3) mView));
	float2 dir = viewN.xy;
	float dirLen = length(dir);

	// A face looking straight at the camera has almost no projected normal.
	// Fall back to a radial direction from the model origin so flat planes,
	// walls, and texture cards still receive a visible outline.
	if (dirLen <= 1e-4f)
	{
		float4 centerW = mul(float4(0.0f, 0.0f, 0.0f, 1.0f), obj.world);
		float4 centerClip = mul(mul(centerW, mView), mProj);
		float centerWAbs = abs(centerClip.w);
		float clipWAbs = abs(clipPos.w);
		if (centerWAbs > 1e-5f && clipWAbs > 1e-5f)
		{
			float2 radial = clipPos.xy / clipPos.w - centerClip.xy / centerClip.w;
			float radialLen = length(radial);
			if (radialLen > 1e-4f)
			{
				dir = radial / radialLen;
				dirLen = radialLen;
			}
		}
	}
	dir = (dirLen > 1e-4f) ? normalize(dir) : float2(0.0f, 0.0f);

	// Editor selection outline uses a stable screen-space width.
	// The slight silhouette boost keeps broad rounded surfaces readable while
	// avoiding the huge world-space expansion seen on large models.
	float3 viewDirW = normalize(CamPos - wpos.xyz);
	float silhouette = 1.0f - saturate(abs(dot(worldN, viewDirW)));
	float widthPx = lerp(2.6f, 3.6f, silhouette);

	float2 clipOffset = dir * widthPx * InvRenderSize * clipPos.w * 2.0f;
	clipPos.xy += clipOffset;

	o.pos = clipPos;
	o.col = obj.color;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float) obj.useTexture;
	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
