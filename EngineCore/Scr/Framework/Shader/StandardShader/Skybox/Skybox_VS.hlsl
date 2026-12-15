#include "../../inc_ShaderHeader.hlsli"

struct VSOut
{
	float4 pos : SV_POSITION;
	float2 ndc : TEXCOORD0;
};

VSOut main(uint vertexId : SV_VertexID)
{
	float2 p;
	if (vertexId == 0)
		p = float2(-1.0f, -1.0f);
	else if (vertexId == 1)
		p = float2(-1.0f, 3.0f);
	else
		p = float2(3.0f, -1.0f);

	VSOut o;
	o.pos = float4(p, 1.0f, 1.0f);

	o.ndc = p;
	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
