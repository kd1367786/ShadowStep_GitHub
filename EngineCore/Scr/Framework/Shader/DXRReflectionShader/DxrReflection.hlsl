struct Payload
{
	float3 color;
	float  hitT;
};

struct Attributes
{
	float2 bary;
};

struct InstanceData
{
	float4 baseColor;
	float metallic;
	float roughness;
	float2 pad;
};

RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float>  gDepth           : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);
Texture2D<float4> gMaterial        : register(t3);
StructuredBuffer<InstanceData> gInstances : register(t4);
RWTexture2D<float4> gOutput : register(u0);

cbuffer cbRay : register(b0)
{
	float4x4 gInvView;
	float4x4 gInvProj;
	float4   gScreenSize;
	float4   gParams0;
	float4   gParams1;
};

float3 SafeNormalize(float3 v, float3 fallback)
{
	float len2 = dot(v, v);
	return (len2 > 1.0e-8f) ? v * rsqrt(len2) : fallback;
}

float3 DecodeNormalVS(float4 nr)
{
	return SafeNormalize(nr.xyz * 2.0f - 1.0f, float3(0.0f, 0.0f, -1.0f));
}

float3 ReconstructViewPosition(float2 uv, float depth)
{
	float2 ndc;
	ndc.x = uv.x * 2.0f - 1.0f;
	ndc.y = (1.0f - uv.y) * 2.0f - 1.0f;
	float4 clip = float4(ndc, depth, 1.0f);
	float4 view = mul(clip, gInvProj);
	return view.xyz / max(abs(view.w), 1.0e-6f);
}

float3 ViewToWorldPos(float3 viewPos)
{
	float4 w = mul(float4(viewPos, 1.0f), gInvView);
	return w.xyz / max(abs(w.w), 1.0e-6f);
}

float3 ViewToWorldDir(float3 viewDir)
{
	return SafeNormalize(mul(float4(viewDir, 0.0f), gInvView).xyz, float3(0.0f, 1.0f, 0.0f));
}

[shader("raygeneration")]
void RayGen()
{
	uint2 pix = DispatchRaysIndex().xy;
	uint2 dim = DispatchRaysDimensions().xy;

	float depth = gDepth.Load(int3(pix, 0));
	float4 mat = gMaterial.Load(int3(pix, 0));
	float4 nr = gNormalRoughness.Load(int3(pix, 0));

	if (depth >= 0.999999f || mat.a < 0.5f)
	{
		gOutput[pix] = float4(0.0f, 0.0f, 0.0f, 0.0f);
		return;
	}

	float roughness = saturate(nr.a);
	float roughFade = 1.0f - smoothstep(gParams1.x, gParams1.y, roughness);
	if (roughFade <= 0.001f && (int)round(gParams0.w) == 0)
	{
		gOutput[pix] = float4(0.0f, 0.0f, 0.0f, 0.0f);
		return;
	}

	float2 uv = (float2(pix) + 0.5f) / max(float2(dim), 1.0f);
	float3 viewPos = ReconstructViewPosition(uv, depth);
	float3 worldPos = ViewToWorldPos(viewPos);
	float3 normalWS = ViewToWorldDir(DecodeNormalVS(nr));
	float3 cameraWS = mul(float4(0.0f, 0.0f, 0.0f, 1.0f), gInvView).xyz;
	float3 viewToSurface = SafeNormalize(worldPos - cameraWS, float3(0.0f, 0.0f, 1.0f));
	float3 reflDir = SafeNormalize(reflect(viewToSurface, normalWS), normalWS);

	RayDesc ray;
	ray.Origin = worldPos + normalWS * max(gParams0.z, 0.001f);
	ray.Direction = reflDir;
	ray.TMin = max(gParams0.z, 0.01f);
	ray.TMax = max(gParams0.y, 1.0f);

	Payload p;
	p.color = 0.0f;
	p.hitT = -1.0f;

	TraceRay(gScene, RAY_FLAG_NONE, 0xFF, 0, 1, 0, ray, p);

	float metallic = saturate(mat.r);
	float alpha = (p.hitT > 0.0f) ? roughFade * lerp(0.35f, 1.0f, metallic) : 0.0f;
	gOutput[pix] = float4(p.color, alpha);
}

[shader("miss")]
void Miss(inout Payload p)
{
	p.color = float3(0.0f, 0.0f, 0.0f);
	p.hitT = -1.0f;
}

[shader("closesthit")]
void ClosestHit(inout Payload p, in Attributes a)
{
	uint id = InstanceID();
	InstanceData inst = gInstances[id];
	float3 color = max(inst.baseColor.rgb, float3(0.08f, 0.08f, 0.08f));

	float edge = saturate(1.0f - min(min(a.bary.x, a.bary.y), 1.0f - a.bary.x - a.bary.y) * 12.0f);
	color = lerp(color, color * 1.12f + 0.04f, edge * 0.10f);

	p.color = color;
	p.hitT = RayTCurrent();
}
