struct PS_IN
{
	float4 pos : SV_POSITION;
	float4 col : COLOR;
};

float4 main(PS_IN i) : SV_TARGET
{
	return i.col;
}
