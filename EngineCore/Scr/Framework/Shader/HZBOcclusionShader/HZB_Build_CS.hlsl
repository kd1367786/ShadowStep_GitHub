cbuffer HZBCB : register(b0)
{
	uint2 g_SourceSize;
	uint2 g_DestinationSize;
};

Texture2D<float> g_SourceDepth : register(t0);
RWTexture2D<float> g_DestinationHZB : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
	if (dispatchThreadId.x >= g_DestinationSize.x || dispatchThreadId.y >= g_DestinationSize.y)
		return;

	// 出力 texel i が覆う縮小元の範囲を「比例」で求める: [floor(i*src/dst), ceil((i+1)*src/dst))。
	// 以前は整数倍率 ceil(src/dst) で basePixel = i*scale としていたため、
	// 奇数サイズの mip (例: 203 -> 101 で scale=3) では位置が最大 1.5 倍に引き伸ばされ、
	// 画面上側の判定に下側（地面など手前）の深度が入り、見えている meshlet を誤って隠れ扱いしていた。
	// 比例範囲なら UV 空間での位置が全 mip で一致し、端数の texel も必ず含むので保守的になる。
	const uint2 id = dispatchThreadId.xy;
	const uint2 begin = (id * g_SourceSize) / g_DestinationSize;
	const uint2 end = min(((id + 1u) * g_SourceSize + g_DestinationSize - 1u) / g_DestinationSize, g_SourceSize);

	// 通常Z(near=0, far=1)で保守的に判定するため、範囲内の最も遠いdepth(max)を保持する。
	float depth = 0.0f;
	[loop]
	for (uint y = begin.y; y < end.y; ++y)
	{
		[loop]
		for (uint x = begin.x; x < end.x; ++x)
		{
			depth = max(depth, g_SourceDepth.Load(int3(x, y, 0)));
		}
	}

	g_DestinationHZB[dispatchThreadId.xy] = depth;
}
