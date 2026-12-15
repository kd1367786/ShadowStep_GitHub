struct VSOutput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
};

VSOutput main(uint vid : SV_VertexID)
{
	VSOutput o;

	// フルスクリーントライアングル
	float2 pos;
	if (vid == 0)
		pos = float2(-1.0, -1.0);
	else if (vid == 1)
		pos = float2(-1.0, 3.0);
	else
		pos = float2(3.0, -1.0);

	o.Pos = float4(pos, 0.0, 1.0);

	// 0～1 の UV 変換（上下反転）
	float2 uv;
	uv.x = (pos.x * 0.5f) + 0.5f;
	uv.y = 1.0f - ((pos.y * 0.5f) + 0.5f);
	o.UV = uv;

	return o;
}
