#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <DirectXMath.h>
#include <array>
#include <cstdint>

// ゲームプレイ用の日向判定の受け渡し。
//
// 「そのワールド座標は描画上、影の中か」を GPU に問い合わせる。
// 判定には描画がライティングで使っているシャドウマップをそのまま引くため、
// 見た目とゲーム判定が食い違わない。
//
// 物理レイキャスト方式との違い:
//   - 遮蔽物になるのは「描画されたメッシュ」。Collider の有無に依存しない
//   - コストがライト数に比例しない。何灯増やしても1ディスパッチのまま
//   - GPU->CPU の読み戻しなので、結果は数フレーム遅れる
//
// 数フレームの遅れは、秒単位で溜まるゲージのような仕組みでは問題にならない。
// 即時性が要る用途には向かない。
namespace RuntimeShadowQuery
{
	// 1フレームに問い合わせられる最大点数。
	static constexpr uint32_t kMaxPoints = 64;

	struct Point
	{
		// 判定したいワールド座標。
		DirectX::XMFLOAT3 worldPos{ 0.0f, 0.0f, 0.0f };
		float pad0 = 0.0f;
		// シャドウの Normal Offset にだけ使う。ゼロなら真上として扱われる。
		DirectX::XMFLOAT3 normal{ 0.0f, 1.0f, 0.0f };
		float pad1 = 0.0f;
	};
	static_assert(sizeof(Point) == 32, "Point must match the HLSL StructuredBuffer layout.");

	struct Result
	{
		// 太陽の可視率。1で完全な日向、0で完全な影。
		// 描画の ComputeShadow と同じ値なので、見えている影の濃さと一致する。
		float sunVisibility = 1.0f;
		// 太陽以外で影を落とすライトのうち、最も強く届いているものの可視率。
		float otherLightVisibility = 0.0f;
		// シャドウマップがこの点の情報を持っていたか。1=持っていた / 0=どのカスケードにも入っていない。
		//
		// 0 のとき sunVisibility は 1 になるが、それは「日向だと分かった」ではなく「分からなかった」。
		// ここを日向として扱うと、シャドウマップの範囲外＝日向になり、
		// 影の中にいてもカメラの位置次第で日向判定が出る。
		// 0 の間は物理レイなど別の方法へ切り替えるか、直前の判定を保つこと。
		float sunShadowDataValid = 0.0f;
		float pad0 = 0.0f;

		bool HasSunShadowData() const noexcept { return sunShadowDataValid > 0.5f; }
	};
	static_assert(sizeof(Result) == 16, "Result must match the HLSL RWStructuredBuffer layout.");

	// 毎フレーム、点を積む前に呼ぶ。
	ENGINECORE_API void BeginFrame() noexcept;

	// 判定点を1つ積む。戻り値は結果を受け取るための添字。
	// kMaxPoints を超えた場合は UINT32_MAX を返す。
	ENGINECORE_API uint32_t Push(const Point& point) noexcept;

	ENGINECORE_API uint32_t GetPendingCount() noexcept;
	ENGINECORE_API const Point* GetPendingData() noexcept;

	// 太陽が判定に効くか。夜は 0 を入れる。Application が毎フレーム設定する。
	ENGINECORE_API void SetSunAboveHorizon(float value) noexcept;
	ENGINECORE_API float GetSunAboveHorizon() noexcept;

	// GPU から戻ってきた結果を差し替える。Application だけが呼ぶ。
	ENGINECORE_API void PublishResults(const Result* results, uint32_t count, uint64_t frameIndex) noexcept;

	// 直近で受け取れた結果。index は Push が返した添字。
	// まだ結果が来ていない添字では false を返す。
	ENGINECORE_API bool TryGetResult(uint32_t index, Result& outResult) noexcept;

	// 保持している結果を捨て、まだ GPU へ投げていないフレーム以降の結果だけを受け付ける。
	// 添字はフレームをまたいで安定しているだけで、どのワールド座標のものかは持たない。
	// そのため Scene 切替や Play 開始をまたぐと、前 Scene の座標とシャドウマップで
	// 計算された結果を新 Scene の同じ添字がそのまま読んでしまう。
	// 切替側からこれを呼び、新しい結果が届くまでは TryGetResult を false に倒す。
	ENGINECORE_API void InvalidateResults() noexcept;

	// 結果が何フレーム遅れているか。デバッグ表示用。
	ENGINECORE_API uint32_t GetResultLatencyFrames() noexcept;
	ENGINECORE_API bool HasResults() noexcept;

	// 現在のフレーム番号を進める。Application が毎フレーム呼ぶ。
	ENGINECORE_API void AdvanceFrame() noexcept;
	ENGINECORE_API uint64_t GetFrameIndex() noexcept;
}
