cbuffer cbPlainFog : register(b0)
{
	float4x4 g_InvProjection;
	float4x4 g_InvView;
	float4   g_ScreenSize;       // x=w, y=h, z=1/w, w=1/h
	float4   g_FogColorDensity;  // xyz=color, w=density
	float4   g_DistanceParams;   // x=start, y=end, z=maxOpacity, w=skyFogAmount
	float4   g_HeightParams;     // x=heightEnable, y=baseHeight, z=falloff, w=strength
	float4   g_PointFogMeta;     // x=count
	float4   g_PointFogA[8];     // xyz=center, w=horizontalRadius
	float4   g_PointFogB[8];     // xyz=color,  w=density
	float4   g_PointFogC[8];     // x=innerRadius, y=maxOpacity, z=verticalRadius, w=enabledShape(shape+1, 0=disabled)
};

Texture2D    g_SceneColor   : register(t0);
Texture2D    g_Depth        : register(t1);
SamplerState g_LinearClamp  : register(s0);
SamplerState g_PointClamp   : register(s1);

#define POINT_FOG_RAYMARCH_SAMPLES 24

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float2 ClampScreenUV(float2 uv)
{
	return clamp(uv, g_ScreenSize.zw * 0.5f, 1.0f - g_ScreenSize.zw * 0.5f);
}

float3 ReconstructViewPosition(float2 uv, float depth)
{
	float2 ndc;
	ndc.x = uv.x * 2.0f - 1.0f;
	ndc.y = (1.0f - uv.y) * 2.0f - 1.0f;

	float4 clip = float4(ndc, depth, 1.0f);
	float4 view = mul(clip, g_InvProjection);
	return view.xyz / max(abs(view.w), 1.0e-6f);
}

float3 ViewToWorld(float3 viewPos)
{
	float4 world = mul(float4(viewPos, 1.0f), g_InvView);
	return world.xyz / max(abs(world.w), 1.0e-6f);
}

float3 ViewDirToWorld(float3 viewDir)
{
	return normalize(mul(float4(viewDir, 0.0f), g_InvView).xyz);
}

float3 GetCameraWorldPosition()
{
	// Use the same ViewToWorld path as reconstructed pixels so row/column-major
	// handling stays consistent with the existing fog code.
	return ViewToWorld(float3(0.0f, 0.0f, 0.0f));
}

float ComputeDistanceFog(float dist)
{
	float startDistance = max(g_DistanceParams.x, 0.0f);
	float endDistance = max(g_DistanceParams.y, startDistance + 0.01f);
	float density = max(g_FogColorDensity.w, 0.0f);

	float d = max(dist - startDistance, 0.0f);
	float expFog = 1.0f - exp(-d * density);

	// The old version multiplied the whole fog by smoothstep(start,end,dist),
	// which made model/terrain fog too weak and left only sky fog visible.
	// Fade only near the start distance, then keep the exponential fog.
	float nearFadeWidth = max((endDistance - startDistance) * 0.08f, 0.25f);
	float nearFade = smoothstep(startDistance, startDistance + nearFadeWidth, dist);

	// Keep a visible far-distance haze even when density is low.
	float rangeFog = smoothstep(startDistance, endDistance, dist) * 0.55f;
	return saturate(max(expFog, rangeFog) * nearFade);
}

float ComputeDepthFallbackFog(float depth)
{
	// Fallback haze based only on the hardware depth value. This keeps distant
	// geometry fogged even if a custom camera projection makes reconstruction weak.
	// Sky pixels are handled separately in main.
	float density = saturate(g_FogColorDensity.w * 12.0f);
	float zFog = smoothstep(0.82f, 0.9995f, depth);
	return zFog * density * 0.45f;
}

float ComputeHeightFog(float3 worldPos, float dist)
{
	if (g_HeightParams.x < 0.5f)
		return 0.0f;

	float startDistance = max(g_DistanceParams.x, 0.0f);
	float endDistance = max(g_DistanceParams.y, startDistance + 0.01f);
	float density = max(g_FogColorDensity.w, 0.0f);
	float baseHeight = g_HeightParams.y;
	float falloff = max(g_HeightParams.z, 0.0f);
	float strength = saturate(g_HeightParams.w);

	// Treat baseHeight as the densest reference height, not as the top of the fog.
	// At or below baseHeight, density is 1 so ground fog is visible around terrain.
	float heightDensity = exp(-max(worldPos.y - baseHeight, 0.0f) * falloff);
	heightDensity = saturate(heightDensity);

	float d = max(dist - startDistance, 0.0f);
	float pathFog = 1.0f - exp(-d * max(density * 0.70f, 0.006f));
	float nearFadeWidth = max((endDistance - startDistance) * 0.05f, 0.25f);
	float nearFade = smoothstep(startDistance, startDistance + nearFadeWidth, dist);

	return saturate(heightDensity * pathFog * strength * nearFade);
}

float RaySphereLength(float3 rayOrigin, float3 rayDir, float maxRayDistance, float3 center, float radius)
{
	float3 oc = rayOrigin - center;
	float b = dot(oc, rayDir);
	float c = dot(oc, oc) - radius * radius;
	float h = b * b - c;
	if (h <= 0.0f)
		return 0.0f;

	h = sqrt(h);
	float t0 = -b - h;
	float t1 = -b + h;
	t0 = max(t0, 0.0f);
	t1 = min(t1, maxRayDistance);
	return max(t1 - t0, 0.0f);
}

float RayBoxLength(float3 rayOrigin, float3 rayDir, float maxRayDistance, float3 center, float3 extents)
{
	float3 safeDir = rayDir;
	safeDir.x = abs(safeDir.x) < 1.0e-5f ? (safeDir.x < 0.0f ? -1.0e-5f : 1.0e-5f) : safeDir.x;
	safeDir.y = abs(safeDir.y) < 1.0e-5f ? (safeDir.y < 0.0f ? -1.0e-5f : 1.0e-5f) : safeDir.y;
	safeDir.z = abs(safeDir.z) < 1.0e-5f ? (safeDir.z < 0.0f ? -1.0e-5f : 1.0e-5f) : safeDir.z;

	float3 bmin = center - extents;
	float3 bmax = center + extents;
	float3 tA = (bmin - rayOrigin) / safeDir;
	float3 tB = (bmax - rayOrigin) / safeDir;
	float3 t0 = min(tA, tB);
	float3 t1 = max(tA, tB);

	float tNear = max(max(t0.x, t0.y), t0.z);
	float tFar = min(min(t1.x, t1.y), t1.z);
	tNear = max(tNear, 0.0f);
	tFar = min(tFar, maxRayDistance);
	return max(tFar - tNear, 0.0f);
}

float ComputePointFogLocalMask(int shape, float3 toPoint, float horizontalRadius, float verticalRadius, float innerRadius)
{
	float horizontalDist = length(toPoint.xz);
	float verticalDist = abs(toPoint.y);

	if (shape == 1) // Box. Axis-aligned around world Y.
	{
		float normalized = max(max(abs(toPoint.x), abs(toPoint.z)) / horizontalRadius,
							   verticalDist / verticalRadius);
		float innerNormalized = saturate(innerRadius / horizontalRadius);
		return 1.0f - smoothstep(innerNormalized, 1.0f, normalized);
	}

	if (shape == 2) // Cylinder.
	{
		float normalized = max(horizontalDist / horizontalRadius,
							   verticalDist / verticalRadius);
		float innerNormalized = saturate(innerRadius / horizontalRadius);
		return 1.0f - smoothstep(innerNormalized, 1.0f, normalized);
	}

	if (shape == 3) // Donut. Inner Radius is the hole radius; Horizontal Radius is the outer radius.
	{
		float holeRadius = clamp(innerRadius, 0.0f, horizontalRadius - 0.001f);
		float tubeRadiusXZ = max((horizontalRadius - holeRadius) * 0.5f, 0.01f);
		float ringCenterRadius = holeRadius + tubeRadiusXZ;
		float normalized = sqrt(((horizontalDist - ringCenterRadius) / tubeRadiusXZ) * ((horizontalDist - ringCenterRadius) / tubeRadiusXZ) +
								(toPoint.y / verticalRadius) * (toPoint.y / verticalRadius));
		return 1.0f - smoothstep(0.72f, 1.0f, normalized);
	}

	// Ellipsoid.
	float normalized = sqrt((horizontalDist / horizontalRadius) * (horizontalDist / horizontalRadius) +
							(verticalDist / verticalRadius) * (verticalDist / verticalRadius));
	float innerNormalized = saturate(innerRadius / horizontalRadius);
	return 1.0f - smoothstep(innerNormalized, 1.0f, normalized);
}

float ComputePointFogBoundingRadius(int shape, float horizontalRadius, float verticalRadius)
{
	if (shape == 1)
	{
		return length(float3(horizontalRadius, verticalRadius, horizontalRadius));
	}

	// Donut/cylinder/ellipsoid are all contained by this Y-up bound.
	return length(float2(horizontalRadius, verticalRadius));
}

bool ComputePointFogRayInterval(float3 rayOrigin, float3 rayDir, float maxRayDistance, float3 center, float boundRadius, out float tMin, out float tMax)
{
	float3 toCenter = center - rayOrigin;
	float tCenter = dot(toCenter, rayDir);
	float distanceSq = max(dot(toCenter, toCenter) - tCenter * tCenter, 0.0f);
	float hSq = boundRadius * boundRadius - distanceSq;
	if (hSq <= 0.0f)
	{
		tMin = 0.0f;
		tMax = 0.0f;
		return false;
	}

	float h = sqrt(hSq);
	tMin = max(tCenter - h, 0.0f);
	tMax = min(tCenter + h, maxRayDistance);
	return tMax > tMin;
}

float ComputePointFogPathMask(int shape, float3 rayOrigin, float3 rayDir, float maxRayDistance, float3 center, float horizontalRadius, float verticalRadius, float innerRadius)
{
	// The previous donut path test used only the closest point to the center.
	// For a ring-shaped fog around the stage this misses the actual ring on sky
	// pixels, so the fog appears only where it is projected onto the sea/terrain.
	// Integrate the local shape mask along the camera ray to make the volume itself
	// visible in the air and to respect verticalRadius as real height thickness.
	float boundRadius = max(ComputePointFogBoundingRadius(shape, horizontalRadius, verticalRadius), 0.01f);

	float tMin = 0.0f;
	float tMax = 0.0f;
	if (!ComputePointFogRayInterval(rayOrigin, rayDir, max(maxRayDistance, 0.001f), center, boundRadius, tMin, tMax))
	{
		return 0.0f;
	}

	float interval = tMax - tMin;
	if (interval <= 0.0f)
	{
		return 0.0f;
	}

	float stepLen = interval / (float)POINT_FOG_RAYMARCH_SAMPLES;
	float integral = 0.0f;

	[unroll]
	for (int s = 0; s < POINT_FOG_RAYMARCH_SAMPLES; ++s)
	{
		float t = tMin + ((float)s + 0.5f) * stepLen;
		float3 samplePos = rayOrigin + rayDir * t;
		float localMask = ComputePointFogLocalMask(shape, samplePos - center, horizontalRadius, verticalRadius, innerRadius);
		integral += saturate(localMask) * stepLen;
	}

	float normalizer = max(max(horizontalRadius, verticalRadius), 0.01f);
	if (shape == 3)
	{
		float holeRadius = clamp(innerRadius, 0.0f, horizontalRadius - 0.001f);
		float tubeRadiusXZ = max((horizontalRadius - holeRadius) * 0.5f, 0.01f);
		normalizer = max(max(tubeRadiusXZ, verticalRadius), 0.01f);
	}

	return saturate(integral / normalizer);
}

float ComputePointFogAmount(int index, float3 worldPos, float3 rayOrigin, float3 rayDir, float rayDistance, bool isSky)
{
	if (g_PointFogC[index].w < 0.5f)
		return 0.0f;

	float3 center = g_PointFogA[index].xyz;
	float horizontalRadius = max(g_PointFogA[index].w, 0.01f);
	float verticalRadius = max(g_PointFogC[index].z, 0.01f);
	float innerRadius = clamp(g_PointFogC[index].x, 0.0f, horizontalRadius - 0.001f);
	float density = max(g_PointFogB[index].w, 0.0f);
	float maxOpacity = saturate(g_PointFogC[index].y);
	int shape = min(max((int)floor(g_PointFogC[index].w + 0.01f) - 1, 0), 3);

	float3 toPoint = worldPos - center;
	float localMask = saturate(ComputePointFogLocalMask(shape, toPoint, horizontalRadius, verticalRadius, innerRadius));

	float effectiveRayDistance = max(rayDistance, 0.001f);
	if (isSky)
	{
		// Sky pixels have no surface depth. Extend the ray far enough to reach
		// large stage-surrounding fog rings instead of stopping at the base fog end.
		float boundRadius = ComputePointFogBoundingRadius(shape, horizontalRadius, verticalRadius);
		float forwardToCenter = dot(center - rayOrigin, rayDir);
		effectiveRayDistance = max(effectiveRayDistance, max(boundRadius, forwardToCenter + boundRadius));
	}

	float pathMask = ComputePointFogPathMask(shape, rayOrigin, rayDir, effectiveRayDistance, center, horizontalRadius, verticalRadius, innerRadius);

	// Geometry inside the volume should remain foggy, but the integrated path term
	// is what makes empty air/sky show the fog height and donut thickness.
	float combinedMask = isSky ? pathMask : max(localMask, pathMask * 0.85f);
	float fog = 1.0f - exp(-combinedMask * density);
	return saturate(fog * maxOpacity);
}

float3 ApplyPointFogs(float3 baseColor, float3 worldPos, float3 rayOrigin, float3 rayDir, float rayDistance, bool isSky)
{
	float3 result = baseColor;
	int count = min((int)g_PointFogMeta.x, 8);
	[loop]
	for (int i = 0; i < count; ++i)
	{
		float amount = ComputePointFogAmount(i, worldPos, rayOrigin, rayDir, rayDistance, isSky);
		float3 pointColor = saturate(g_PointFogB[i].xyz);
		result = lerp(result, pointColor, amount);
	}
	return result;
}

float4 main(PSInput input) : SV_TARGET
{
	float2 uv = ClampScreenUV(input.UV);
	float4 color = g_SceneColor.Sample(g_LinearClamp, uv);
	float depth = g_Depth.SampleLevel(g_PointClamp, uv, 0).r;
	float3 fogColor = saturate(g_FogColorDensity.xyz);
	float maxOpacity = saturate(g_DistanceParams.z);
	float3 cameraWorld = GetCameraWorldPosition();

	if (depth >= 0.999999f)
	{
		float3 farView = ReconstructViewPosition(uv, 0.99999f);
		float3 rayDir = ViewDirToWorld(normalize(farView));
		float skyRayDistance = max(g_DistanceParams.y, 1000.0f);
		float3 skyWorld = cameraWorld + rayDir * skyRayDistance;

		float skyFog = saturate(g_DistanceParams.w) * maxOpacity;
		color.rgb = lerp(color.rgb, fogColor, skyFog);
		color.rgb = ApplyPointFogs(color.rgb, skyWorld, cameraWorld, rayDir, skyRayDistance, true);
		return color;
	}

	float3 viewPos = ReconstructViewPosition(uv, depth);
	float dist = length(viewPos);
	if (dist <= 1.0e-5f)
	{
		float3 farView = ReconstructViewPosition(uv, 0.99999f);
		float3 rayDir = ViewDirToWorld(normalize(farView));
		float fallbackDistance = max(g_DistanceParams.y, 1000.0f);
		float3 fallbackWorld = cameraWorld + rayDir * fallbackDistance;

		float fallbackFog = ComputeDepthFallbackFog(depth) * maxOpacity;
		color.rgb = lerp(color.rgb, fogColor, fallbackFog);
		color.rgb = ApplyPointFogs(color.rgb, fallbackWorld, cameraWorld, rayDir, fallbackDistance, true);
		return color;
	}

	float3 worldPos = ViewToWorld(viewPos);
	float3 rayDir = normalize(worldPos - cameraWorld);

	float distanceFog = ComputeDistanceFog(dist);
	distanceFog = max(distanceFog, ComputeDepthFallbackFog(depth));

	float heightFog = ComputeHeightFog(worldPos, dist);
	float fog = saturate(distanceFog + heightFog * (1.0f - distanceFog));
	fog = saturate(fog * maxOpacity);

	color.rgb = lerp(color.rgb, fogColor, fog);
	color.rgb = ApplyPointFogs(color.rgb, worldPos, cameraWorld, rayDir, dist, false);
	return color;
}
