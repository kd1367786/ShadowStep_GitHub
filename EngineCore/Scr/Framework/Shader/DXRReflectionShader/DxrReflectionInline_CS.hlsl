struct InstanceData
{
	float4 baseColor;
	float metallic;
	float roughness;
	uint vertexOffset;
	uint indexOffset;
	uint indexCount;
	uint baseColorSrvIndex;
	uint metallicRoughnessSrvIndex;
	uint flags;
	uint pad0;
	float4 worldCol0;
	float4 worldCol1;
	float4 worldCol2;
};

struct DxrVertex
{
	float3 position;
	float3 normal;
	float4 color;
	float2 uv;
};

RaytracingAccelerationStructure gScene : register(t0);
Texture2D<float>  gDepth           : register(t1);
Texture2D<float4> gNormalRoughness : register(t2);
Texture2D<float4> gMaterial        : register(t3);
StructuredBuffer<InstanceData> gInstances : register(t4);
Texture2D<float4> gSceneColor      : register(t5);
StructuredBuffer<DxrVertex> gVertices : register(t6);
StructuredBuffer<uint> gIndices : register(t7);
Texture2D<float4> gBaseColorTextures[32768] : register(t8);
SamplerState gLinearWrap : register(s0);
RWTexture2D<float4> gOutput : register(u0);

cbuffer cbRay : register(b0)
{
	float4x4 gInvView;
	float4x4 gInvProj;
	float4x4 gViewProj;
	float4   gScreenSize;
	float4   gParams0;
	float4   gParams1;
	float4   gParams2;
};

static const uint DXR_INVALID_SRV = 0xffffffffu;

void StoreReflectionBlock(uint2 basePix, uint2 dim, uint traceStep, float4 value)
{
	[loop]
	for (uint y = 0; y < traceStep; ++y)
	{
		uint py = basePix.y + y;
		if (py >= dim.y) break;

		[loop]
		for (uint x = 0; x < traceStep; ++x)
		{
			uint px = basePix.x + x;
			if (px >= dim.x) break;
			gOutput[uint2(px, py)] = value;
		}
	}
}

float Luma(float3 c)
{
	return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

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
	return view.xyz / max(view.w, 1.0e-6f);
}

float3 ViewToWorldPos(float3 viewPos)
{
	float4 w = mul(float4(viewPos, 1.0f), gInvView);
	return w.xyz / max(w.w, 1.0e-6f);
}

float3 ViewToWorldDir(float3 viewDir)
{
	return SafeNormalize(mul(float4(viewDir, 0.0f), gInvView).xyz, float3(0.0f, 1.0f, 0.0f));
}


bool LoadWorldPositionAtPixel(int2 p, uint2 dim, out float3 worldPos)
{
	worldPos = 0.0f;
	if (p.x < 0 || p.y < 0 || p.x >= (int)dim.x || p.y >= (int)dim.y)
		return false;

	float d = gDepth.Load(int3(p, 0));
	if (d >= 0.999999f)
		return false;

	float2 uv = (float2(p) + 0.5f) / max(float2(dim), float2(1.0f, 1.0f));
	worldPos = ViewToWorldPos(ReconstructViewPosition(uv, d));
	return all(isfinite(worldPos));
}

bool BuildReceiverGeometryNormal(uint2 pix, uint2 dim, float3 centerWS, float3 shadingNormalWS, out float3 geoNormalWS)
{
	geoNormalWS = shadingNormalWS;

	int2 ip = int2(pix);
	float3 leftWS, rightWS, upWS, downWS;
	bool hasL = LoadWorldPositionAtPixel(ip + int2(-1, 0), dim, leftWS);
	bool hasR = LoadWorldPositionAtPixel(ip + int2( 1, 0), dim, rightWS);
	bool hasU = LoadWorldPositionAtPixel(ip + int2( 0,-1), dim, upWS);
	bool hasD = LoadWorldPositionAtPixel(ip + int2( 0, 1), dim, downWS);

	float3 dx = 0.0f;
	float3 dy = 0.0f;
	bool okX = false;
	bool okY = false;

	if (hasL && hasR)
	{
		dx = rightWS - leftWS;
		okX = dot(dx, dx) > 1.0e-8f;
	}
	else if (hasR)
	{
		dx = rightWS - centerWS;
		okX = dot(dx, dx) > 1.0e-8f;
	}
	else if (hasL)
	{
		dx = centerWS - leftWS;
		okX = dot(dx, dx) > 1.0e-8f;
	}

	if (hasU && hasD)
	{
		dy = downWS - upWS;
		okY = dot(dy, dy) > 1.0e-8f;
	}
	else if (hasD)
	{
		dy = downWS - centerWS;
		okY = dot(dy, dy) > 1.0e-8f;
	}
	else if (hasU)
	{
		dy = centerWS - upWS;
		okY = dot(dy, dy) > 1.0e-8f;
	}

	if (!okX || !okY)
		return false;

	float3 n = cross(dx, dy);
	float len2 = dot(n, n);
	if (len2 <= 1.0e-10f)
		return false;

	n *= rsqrt(len2);
	if (dot(n, shadingNormalWS) < 0.0f)
		n = -n;

	if (dot(n, shadingNormalWS) < 0.32f)
		return false;

	geoNormalWS = n;
	return true;
}

bool ProjectWorldToPixel(float3 worldPos, uint2 dim, out int2 outPix, out float outDepth)
{
	float4 clip = mul(float4(worldPos, 1.0f), gViewProj);
	if (clip.w <= 1.0e-5f)
	{
		outPix = int2(-1, -1);
		outDepth = 1.0f;
		return false;
	}

	float3 ndc = clip.xyz / clip.w;
	outDepth = ndc.z;
	float2 uv = float2(ndc.x * 0.5f + 0.5f, 1.0f - (ndc.y * 0.5f + 0.5f));
	int2 pix = int2(uv * float2(dim));
	outPix = pix;
	return (ndc.x >= -1.0f && ndc.x <= 1.0f &&
			ndc.y >= -1.0f && ndc.y <= 1.0f &&
			ndc.z >= 0.0f && ndc.z <= 1.0f &&
			pix.x >= 0 && pix.y >= 0 && pix.x < (int)dim.x && pix.y < (int)dim.y);
}

float3 TransformInstancePosition(InstanceData inst, float3 p)
{
	float4 hp = float4(p, 1.0f);
	return float3(dot(hp, inst.worldCol0), dot(hp, inst.worldCol1), dot(hp, inst.worldCol2));
}

bool LoadTriangleData(InstanceData inst, uint primitiveIndex, out uint i0, out uint i1, out uint i2)
{
	i0 = 0;
	i1 = 0;
	i2 = 0;

	if (inst.indexCount < 3)
		return false;

	uint triBaseLocal = primitiveIndex * 3;
	if (triBaseLocal + 2 >= inst.indexCount)
		return false;

	i0 = gIndices[inst.indexOffset + triBaseLocal + 0] + inst.vertexOffset;
	i1 = gIndices[inst.indexOffset + triBaseLocal + 1] + inst.vertexOffset;
	i2 = gIndices[inst.indexOffset + triBaseLocal + 2] + inst.vertexOffset;
	return true;
}

bool LoadHitAttributes(InstanceData inst, uint primitiveIndex, float2 bary, out float3 vertexColor, out float2 uv)
{
	vertexColor = float3(1.0f, 1.0f, 1.0f);
	uv = float2(0.0f, 0.0f);

	uint i0, i1, i2;
	if (!LoadTriangleData(inst, primitiveIndex, i0, i1, i2))
		return false;

	float w0 = saturate(1.0f - bary.x - bary.y);
	float w1 = saturate(bary.x);
	float w2 = saturate(bary.y);

	vertexColor = gVertices[i0].color.rgb * w0 + gVertices[i1].color.rgb * w1 + gVertices[i2].color.rgb * w2;
	vertexColor = max(vertexColor, float3(0.025f, 0.025f, 0.025f));

	uv = gVertices[i0].uv * w0 + gVertices[i1].uv * w1 + gVertices[i2].uv * w2;
	return true;
}

bool LoadHitWorldNormal(InstanceData inst, uint primitiveIndex, float3 rayDir, out float3 hitNormalWS)
{
	hitNormalWS = float3(0.0f, 1.0f, 0.0f);

	uint i0, i1, i2;
	if (!LoadTriangleData(inst, primitiveIndex, i0, i1, i2))
		return false;

	float3 p0 = TransformInstancePosition(inst, gVertices[i0].position);
	float3 p1 = TransformInstancePosition(inst, gVertices[i1].position);
	float3 p2 = TransformInstancePosition(inst, gVertices[i2].position);

	float3 n = cross(p1 - p0, p2 - p0);
	float len2 = dot(n, n);
	if (len2 <= 1.0e-10f)
		return false;

	n *= rsqrt(len2);
	if (dot(n, -rayDir) < 0.0f)
		n = -n;
	hitNormalWS = n;
	return true;
}

float3 ClampReflectionEnergy(float3 reflection, float3 receiverScene)
{
	reflection = max(reflection, 0.0f);
	float sceneLuma = max(Luma(receiverScene), 0.030f);
	float reflLuma = Luma(reflection);

	float maxLuma = sceneLuma * 1.35f + 0.28f;
	if (reflLuma > maxLuma)
		reflection *= maxLuma / max(reflLuma, 1.0e-4f);

	return min(reflection, float3(5.0f, 5.0f, 5.0f));
}

float3 SampleHitAlbedo(InstanceData inst, float2 uv, float3 vertexColor, out bool usedTexture)
{
	usedTexture = false;
	float3 safeVertexColor = max(vertexColor, float3(0.04f, 0.04f, 0.04f));
	float3 albedo = max(inst.baseColor.rgb * safeVertexColor, float3(0.018f, 0.018f, 0.018f));

	if ((inst.flags & 1u) != 0u && inst.baseColorSrvIndex != DXR_INVALID_SRV)
	{
		float textureLod = (gParams2.x > 1.0f) ? min(3.25f, log2(max(gParams2.x, 1.0f)) + 1.10f) : 0.0f;
		float4 tex = gBaseColorTextures[NonUniformResourceIndex(inst.baseColorSrvIndex)].SampleLevel(gLinearWrap, uv, textureLod);

		albedo *= max(tex.rgb, float3(0.010f, 0.010f, 0.010f));
		usedTexture = true;
	}

	return max(albedo, float3(0.012f, 0.012f, 0.012f));
}

void SampleHitMetallicRoughness(InstanceData inst, float2 uv, out float metallic, out float roughness)
{
	metallic = saturate(inst.metallic);
	roughness = saturate(inst.roughness);

	if ((inst.flags & 2u) != 0u && inst.metallicRoughnessSrvIndex != DXR_INVALID_SRV)
	{
		float textureLod = (gParams2.x > 1.0f) ? min(3.25f, log2(max(gParams2.x, 1.0f)) + 1.10f) : 0.0f;
		float4 mr = gBaseColorTextures[NonUniformResourceIndex(inst.metallicRoughnessSrvIndex)].SampleLevel(gLinearWrap, uv, textureLod);
		roughness = saturate(max(0.02f, roughness) * mr.g);
		metallic = saturate(metallic * mr.b);
	}

	roughness = clamp(roughness, 0.02f, 1.0f);
}

float3 BuildFastMaterialHitColor(InstanceData inst, float3 reflDir, float3 hitNormalWS)
{
	float3 base = max(inst.baseColor.rgb, float3(0.018f, 0.018f, 0.018f));
	float hitMetallic = saturate(inst.metallic);
	float hitRoughness = clamp(saturate(inst.roughness), 0.02f, 1.0f);

	float3 keyDir = SafeNormalize(float3(-0.38f, 0.82f, -0.42f), float3(0.0f, 1.0f, 0.0f));
	float ndl = saturate(dot(hitNormalWS, keyDir));
	float sky = saturate(reflDir.y * 0.5f + 0.5f);
	float3 envTint = lerp(float3(0.12f, 0.13f, 0.14f), float3(0.48f, 0.54f, 0.62f), sky);

	float diffuseWeight = (1.0f - hitMetallic) * lerp(0.86f, 0.46f, hitRoughness);
	float specWeight = lerp(0.08f, 0.62f, hitMetallic) * lerp(1.0f, 0.30f, hitRoughness);
	return max(base * (0.30f + 0.70f * ndl) * diffuseWeight + lerp(float3(0.50f, 0.53f, 0.58f), base, hitMetallic) * envTint * specWeight, 0.0f);
}

float3 BuildMaterialHitColor(InstanceData inst, float3 reflDir, float3 hitNormalWS, float3 vertexColor, float2 hitUv, out bool usedTexture)
{
	float3 base = SampleHitAlbedo(inst, hitUv, vertexColor, usedTexture);

	float hitMetallic;
	float hitRoughness;
	SampleHitMetallicRoughness(inst, hitUv, hitMetallic, hitRoughness);

	float3 keyDir = SafeNormalize(float3(-0.38f, 0.82f, -0.42f), float3(0.0f, 1.0f, 0.0f));
	float ndl = saturate(dot(hitNormalWS, keyDir));
	float sky = saturate(reflDir.y * 0.5f + 0.5f);
	float3 envTint = lerp(float3(0.12f, 0.13f, 0.14f), float3(0.48f, 0.54f, 0.62f), sky);

	float diffuseWeight = (1.0f - hitMetallic) * lerp(0.92f, 0.52f, hitRoughness);
	float specWeight = lerp(0.10f, 0.70f, hitMetallic) * lerp(1.0f, 0.34f, hitRoughness);
	float3 diffuse = base * (0.30f + 0.70f * ndl) * diffuseWeight;
	float3 specular = lerp(float3(0.55f, 0.58f, 0.62f), base, hitMetallic) * envTint * specWeight;

	float3 shaded = diffuse + specular + base * envTint * 0.10f;
	return max(shaded, 0.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
	uint2 dim = uint2((uint)gScreenSize.x, (uint)gScreenSize.y);
	int debugMode = (int)round(gParams0.w);
	int traceMode = (int)round(gParams1.w);
	bool materialOnlyHit = (gParams2.y > 0.5f);
	bool resolveMaterialOnlyColorFromScene = (gParams2.z > 0.5f);
	bool checkerboardTrace = (gParams2.w > 0.5f);

	uint traceStep = (uint)round(gParams2.x);
	traceStep = (debugMode == 0) ? min(max(traceStep, 1u), 4u) : 1u;
	uint2 traceDim = (dim + traceStep - 1u) / traceStep;
	if (tid.x >= traceDim.x || tid.y >= traceDim.y)
		return;

	uint2 basePix = tid.xy * traceStep;
	uint2 pix = min(basePix + traceStep / 2u, dim - 1u);

	if (checkerboardTrace && (((pix.x + pix.y) & 1u) != 0u))
	{
		gOutput[pix] = float4(0.0f, 0.0f, 0.0f, 0.0f);
		return;
	}

	float depth = gDepth.Load(int3(pix, 0));
	float4 nr = gNormalRoughness.Load(int3(pix, 0));
	float4 mat = gMaterial.Load(int3(pix, 0));
	float4 receiverScene = gSceneColor.Load(int3(pix, 0));

	// Material.a between 0.5 and 0.9 is used by Lit_PS as a contact-shadow-suppression marker for deforming meshes.
	// It is still a valid GBuffer receiver, so DXR must only reject truly invalid pixels.
	if (depth >= 0.999999f || mat.a < 0.50f)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	float roughness = saturate(mat.g);
	float metallicForWaterClass = saturate(mat.r);
	if (metallicForWaterClass < 0.08f && roughness < 0.66f)
	{
		// 波水面のDXRは低すぎるroughnessだと、サブピクセルの強い反射が白い筋になる。
		// 反射は残すが、白い線にならない粗さへ寄せる。
		roughness = max(roughness, 0.62f);
	}
	float roughStart = min(gParams1.x, gParams1.y);
	float roughEnd = max(gParams1.x + 0.001f, gParams1.y);
	float surfaceResponse = saturate(1.0f - smoothstep(roughStart, roughEnd, roughness));

	if (surfaceResponse <= 0.001f && debugMode == 0)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	float2 uv = (float2(pix) + 0.5f) / max(float2(dim), float2(1.0f, 1.0f));
	float3 viewPos = ReconstructViewPosition(uv, depth);
	float3 worldPos = ViewToWorldPos(viewPos);
	float3 normalWS = ViewToWorldDir(DecodeNormalVS(nr));
	float3 cameraWS = mul(float4(0.0f, 0.0f, 0.0f, 1.0f), gInvView).xyz;

	if (abs(normalWS.y) > 0.78f)
	{
		float3 flatN = (normalWS.y >= 0.0f) ? float3(0.0f, 1.0f, 0.0f) : float3(0.0f, -1.0f, 0.0f);
		float flatWeight = saturate(surfaceResponse * (1.0f - roughness));
		normalWS = SafeNormalize(lerp(normalWS, flatN, flatWeight * 0.88f), normalWS);
	}

	float3 viewToSurface = SafeNormalize(worldPos - cameraWS, float3(0.0f, 0.0f, 1.0f));
	float3 reflDir = SafeNormalize(reflect(viewToSurface, normalWS), normalWS);

	if (dot(reflDir, normalWS) <= 1.0e-4f && debugMode == 0)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	RayDesc ray;
	float bias = max(gParams0.z, 0.002f);
	ray.Origin = worldPos + normalWS * bias + reflDir * max(bias * 0.20f, 0.006f);
	ray.Direction = reflDir;
	ray.TMin = max(bias * 2.25f, 0.040f);
	ray.TMax = max(gParams0.y, 1.0f);

	RayQuery<RAY_FLAG_NONE> q;
	q.TraceRayInline(gScene, RAY_FLAG_FORCE_OPAQUE, 0xFF, ray);
	while (q.Proceed()) { }

	bool hit = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT);
	if (!hit)
	{
		StoreReflectionBlock(basePix, dim, traceStep, (debugMode == 3) ? float4(0.0f, 0.0f, 0.16f, 0.22f) : float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	uint id = q.CommittedInstanceID();
	uint count = (uint)max(gParams1.z, 0.0f);
	if (count == 0)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}
	id = min(id, count - 1);
	InstanceData inst = gInstances[id];

	float hitT = q.CommittedRayT();
	if (hitT <= ray.TMin + 1.0e-4f && debugMode == 0)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	float3 hitNormalWS = SafeNormalize(-ray.Direction, normalWS);
	if (!materialOnlyHit)
	{
		if (!LoadHitWorldNormal(inst, q.CommittedPrimitiveIndex(), ray.Direction, hitNormalWS))
		{
			StoreReflectionBlock(basePix, dim, traceStep, (debugMode == 3) ? float4(0.48f, 0.0f, 0.0f, 0.55f) : float4(0.0f, 0.0f, 0.0f, 0.0f));
			return;
		}
	}

	float hitFacing = dot(hitNormalWS, -ray.Direction);
	if (hitFacing <= 0.045f && debugMode == 0)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	float3 hitWS = ray.Origin + ray.Direction * hitT;

	float sameSurfaceN = dot(hitNormalWS, normalWS);
	float receiverPlaneSep = abs(dot(hitWS - worldPos, normalWS));
	bool nearSameSurface = (hitT < max(0.32f, bias * 5.0f)) && sameSurfaceN > 0.86f && receiverPlaneSep < max(0.055f, bias * 2.0f);
	if (nearSameSurface && debugMode == 0)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	int2 hitPix;
	float hitDepth;
	bool hitOnScreen = ProjectWorldToPixel(hitWS, dim, hitPix, hitDepth);
	bool sameVisibleSurface = false;
	bool canSampleSceneHit = false;
	if (hitOnScreen)
	{
		float sceneDepth = gDepth.Load(int3(hitPix, 0));
		float depthTolerance = 0.0045f + saturate(hitT / max(gParams0.y, 1.0f)) * 0.0180f;
		sameVisibleSurface = (sceneDepth < 0.999999f) && (abs(sceneDepth - hitDepth) <= depthTolerance);
		canSampleSceneHit = (sceneDepth < 0.999999f) && (hitDepth >= 0.0f && hitDepth <= 1.0f) && (abs(sceneDepth - hitDepth) <= depthTolerance * 2.25f);
	}

	if (hitOnScreen && sameVisibleSurface)
	{
		float2 dp = float2(hitPix) - float2(pix);
		if (dot(dp, dp) <= 9.0f && hitT < max(0.75f, bias * 10.0f) && debugMode == 0)
		{
			StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
			return;
		}
	}

	if (traceMode != 0 && hitOnScreen && sameVisibleSurface)
	{
		if (debugMode == 1)
		{
			StoreReflectionBlock(basePix, dim, traceStep, float4(0.22f, 0.22f, 0.22f, 1.0f));
			return;
		}
		if (debugMode == 3)
		{
			StoreReflectionBlock(basePix, dim, traceStep, float4(0.02f, 0.28f, 0.02f, 0.38f));
			return;
		}

		StoreReflectionBlock(basePix, dim, traceStep, float4(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}

	float3 vertexColor = float3(1.0f, 1.0f, 1.0f);
	float2 hitUv = float2(0.0f, 0.0f);
	if (!materialOnlyHit)
	{
		LoadHitAttributes(inst, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), vertexColor, hitUv);
	}

	bool usedBaseTexture = false;
	bool usedSceneColorResolve = false;
	float3 reflectedColor = float3(0.0f, 0.0f, 0.0f);
	if (materialOnlyHit)
	{
		reflectedColor = BuildFastMaterialHitColor(inst, reflDir, hitNormalWS);
		if (resolveMaterialOnlyColorFromScene && canSampleSceneHit)
		{
			float3 sceneHitColor = gSceneColor.Load(int3(hitPix, 0)).rgb;
			float sceneHitLuma = Luma(sceneHitColor);
			bool sceneHitFinite = (sceneHitColor.x == sceneHitColor.x) && (sceneHitColor.y == sceneHitColor.y) && (sceneHitColor.z == sceneHitColor.z) &&
								  all(abs(sceneHitColor) < float3(65000.0f, 65000.0f, 65000.0f));
			if (sceneHitLuma > 0.010f && sceneHitFinite)
			{
				reflectedColor = lerp(reflectedColor, sceneHitColor, 0.88f);
				usedBaseTexture = true;
				usedSceneColorResolve = true;
			}
		}
	}
	else
	{
		reflectedColor = BuildMaterialHitColor(inst, reflDir, hitNormalWS, vertexColor, hitUv, usedBaseTexture);
	}

	float metallic = saturate(mat.r);
	float smoothness = saturate(1.0f - roughness);
	float fresnel = pow(saturate(1.0f - dot(-viewToSurface, normalWS)), 5.0f);

	float receiverReflectance = lerp(0.20f, 0.94f, metallic) * lerp(0.74f, 1.0f, fresnel);
	float waterLikeReceiver = smoothness * (1.0f - metallic);
	receiverReflectance = max(receiverReflectance, metallic * smoothness * 0.72f);
	receiverReflectance = max(receiverReflectance, waterLikeReceiver * lerp(0.10f, 0.22f, fresnel));

	float distanceFade = saturate(1.0f - hitT / max(gParams0.y, 1.0f));
	float raySurfaceAngle = saturate(dot(reflDir, normalWS));
	float stableRay = smoothstep(0.040f, 0.160f, raySurfaceAngle);
	float alpha = saturate(surfaceResponse * receiverReflectance * stableRay * lerp(0.40f, 0.92f, distanceFade) * saturate(gParams0.x));

	float colorSpread = max(reflectedColor.r, max(reflectedColor.g, reflectedColor.b)) - min(reflectedColor.r, min(reflectedColor.g, reflectedColor.b));
	if (colorSpread < 0.060f && Luma(reflectedColor) > 0.34f)
		alpha *= (usedBaseTexture ? 0.34f : 0.20f);
	if (usedSceneColorResolve)
		alpha = max(alpha, surfaceResponse * receiverReflectance * 0.40f * saturate(gParams0.x));

	reflectedColor = ClampReflectionEnergy(reflectedColor, receiverScene.rgb);
	if (waterLikeReceiver > 0.18f)
	{
		float receiverLuma = max(Luma(receiverScene.rgb), 0.035f);
		float reflLuma = Luma(reflectedColor);
		float maxWaterLuma = receiverLuma * 0.72f + 0.10f;
		if (reflLuma > maxWaterLuma)
		{
			reflectedColor *= maxWaterLuma / max(reflLuma, 1.0e-4f);
		}

		float chroma = max(reflectedColor.r, max(reflectedColor.g, reflectedColor.b)) - min(reflectedColor.r, min(reflectedColor.g, reflectedColor.b));
		float whiteLine = saturate((reflLuma - receiverLuma * 0.70f) * 2.0f) * saturate(1.0f - chroma * 3.0f);
		reflectedColor = lerp(reflectedColor, receiverScene.rgb, whiteLine * 0.42f);
		alpha *= lerp(0.46f, 0.74f, saturate(chroma * 4.0f));
	}

	if (debugMode == 1)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(alpha.xxx, 1.0f));
		return;
	}
	if (debugMode == 2)
	{
		StoreReflectionBlock(basePix, dim, traceStep, float4(reflectedColor, 1.0f));
		return;
	}
	if (debugMode == 3)
	{
		float3 classColor = usedBaseTexture ? float3(0.02f, 0.15f, 0.64f) : float3(0.56f, 0.36f, 0.04f);
		StoreReflectionBlock(basePix, dim, traceStep, float4(lerp(classColor, reflectedColor, 0.55f), max(alpha, 0.30f)));
		return;
	}

	StoreReflectionBlock(basePix, dim, traceStep, float4(reflectedColor, alpha));
}
