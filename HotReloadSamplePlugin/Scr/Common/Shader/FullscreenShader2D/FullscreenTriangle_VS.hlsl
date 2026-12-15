struct VSOutput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

VSOutput main(uint vertexId : SV_VertexID)
{
	VSOutput o;
	float2 pos;
	pos.x = (vertexId == 2) ? 3.0f : -1.0f;
	pos.y = (vertexId == 1) ? 3.0f : -1.0f;
	o.Pos = float4(pos, 0.0f, 1.0f);
	o.UV = float2(pos.x * 0.5f + 0.5f, 1.0f - (pos.y * 0.5f + 0.5f));
	return o;
}
