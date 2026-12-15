#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <DirectXMath.h>
#include <array>
#include <cstdint>

// 地面へ投影するゲームプレイ表示（視界コーン、攻撃予告、影の範囲表示）の受け渡し。
//
// メッシュを組まず、深度バッファからワールド座標を復元してピクセルごとに
// 「その地点は扇の中か／輪の上か」を判定する方式を取る。
// そのため分割数の概念が無く、距離を変えても縁は滑らかなまま。
// 地面追従は深度そのものなので、坂・階段・小物の上まで自動で沿う。
//
// RuntimePlainFogSettings と同じ流儀で、プラグイン側の System が毎フレーム
// BeginFrame() -> Push() し、Application が描画時に読む。
namespace RuntimeGroundIndicators
{
	// 1フレームに描ける最大数。超えた分は捨てる。
	static constexpr uint32_t kMaxIndicators = 8;
	// 遮蔽距離テーブルの分割数。扇の角度範囲をこの数で等分する。
	// 視界75度なら1スロット約2.3度。従来のメッシュ28分割より細かい。
	static constexpr uint32_t kOcclusionSlots = 32;

	enum class Kind : uint32_t
	{
		// 視界コーン。扇形＋距離フェード＋外側へ流れるスキャン線＋外周の縁取り。
		VisionCone = 0,
		// 攻撃予告。薄い範囲＋中心から外周へ広がる輪。輪が外周に重なった瞬間が命中。
		AttackTelegraph = 1,
		// 安全域オーバーレイ。範囲内の地面を「影＝安全 / 日向＝危険」で塗り分ける。
		// ゲーム判定とまったく同じ ComputeShadow を使うので、
		// 見えている境界がそのまま安全境界になる。太陽が動けば表示も動く。
		//
		// 見え方: 影の中は面全体を薄く塗って斜めの縞を流し、日向側は境界の近くだけ暖色で警告、
		// 境界は画面上で一定の太さのくっきりした線＋やわらかい光で描く。
		//
		// このモードだけ意味が変わるフィールド:
		//   progress01    = 日向とみなすしきい値（ゲーム側の判定と同じ値を渡す）
		//   alert         = 太陽の寄与（夜は0）
		//   time          = 縞を流し、線を明滅させる時計（秒）
		//   baseColor     = 安全側（影）の塗りの色。a は面全体の濃さ
		//   accentColor   = 危険側（日向）の警告の色。a は境界付近の濃さ
		//   edgeColor     = 境界線の色
		//   farAlphaRatio = 日向側の警告の帯の幅（m = 値 × 4、下限 0.3m）
		//   fadeCurve     = 帯の外の日向に残す塗りの割合（0で境界付近だけ）
		SafeShadow = 2,
		// 解放ゾーン。「ここに入れば○○が起きる」地点を示す全周の円。
		// 薄い塗り＋外周の輪＋回る破線＋中心へ流れ込む波で「待っている場所」に見せ、
		// 起動した瞬間は中心から外周へ光の波が走る。
		//
		// このモードだけ意味が変わるフィールド:
		//   baseColor     = 円の中の塗り
		//   accentColor   = 外周の輪・破線・流れ込む波の色（拒否時の色替えは CPU 側で済ませる）
		//   edgeColor     = 起動時に広がる光の波の色
		//   progress01    = 起動の度合い（0=待機、1=プレイヤーが入って光り切った）
		//   alert         = 起動の波の進み（0 または 1 で非表示、その間だけ中心→外周へ走る）
		//   scanStrength  = 回る破線の強さ
		//   rimStrength   = 外周の輪の強さ
		//   ringThickness = 外周の輪の太さ
		UnlockZone = 3,
	};

	struct Indicator
	{
		Kind kind = Kind::VisionCone;

		// 扇の要の位置。視界コーンは見る側の足元、攻撃予告は攻撃の中心。
		// Y は判定に使わない（水平距離で見る）が、高さ方向の減衰に使う。
		DirectX::XMFLOAT3 origin{ 0.0f, 0.0f, 0.0f };
		// 前方向のワールドYaw（ラジアン）。atan2(forwardX, forwardZ) と同じ基準。
		float forwardYawRadians = 0.0f;

		float range = 8.0f;
		float innerRadius = 0.0f;
		float arcDegrees = 75.0f;

		// 塗りつぶし色。a は全体の濃さ。
		DirectX::XMFLOAT4 baseColor{ 0.95f, 0.06f, 0.03f, 0.20f };
		// 視界コーンでは外周の縁取り色、攻撃予告では広がる輪の色。a は強さ。
		// 攻撃予告の輪は「開始色→着弾色」の補間を CPU 側で済ませてここへ入れる。
		DirectX::XMFLOAT4 accentColor{ 1.0f, 0.42f, 0.18f, 0.60f };
		// 攻撃予告の外周（＝輪の到達位置）の縁取り色。a は強さ。
		DirectX::XMFLOAT4 edgeColor{ 1.0f, 0.42f, 0.18f, 0.60f };

		// 地面投影なので、壁や本人の胴体まで塗らないよう高さで減衰させる。
		// origin の高さからこの距離だけ離れると消える。坂や階段には乗ってほしいので、
		// 小さくしすぎると起伏で範囲が途切れる。
		float verticalFalloff = 2.0f;

		// 攻撃予告の輪の進捗。0で内周、1で外周ぴったり（＝命中の瞬間）。
		float progress01 = 0.0f;
		// スキャン線やパルスのアニメーション用。秒。
		float time = 0.0f;
		// 警戒度。0..1。視界コーンの色と脈動に効く。
		float alert = 0.0f;

		// 視界距離いっぱいの位置に残す濃さの割合。0で完全に消える。
		float farAlphaRatio = 0.06f;
		// 距離フェードの効き方。1で直線的、大きいほど手前が濃いまま遠くで一気に薄くなる。
		float fadeCurve = 1.6f;
		// 外側へ流れるスキャン線の強さ。0で消える。
		float scanStrength = 0.22f;
		// 外周の縁取りの強さ。0で縁取りなし。
		float rimStrength = 0.45f;

		// 攻撃予告の線の太さ（ワールド単位）。
		float ringThickness = 0.18f;
		float edgeThickness = 0.10f;

		// 遮蔽テーブルが有効か。false なら range まで遮蔽なしとして扱う。
		bool occlusionValid = false;
		// 扇の角度範囲を kOcclusionSlots で等分した、各方向の到達距離。
		// 壁に当たった方向はそこで打ち切られる。
		// AI の Line of Sight と同じ物理ワールドを引いた結果を入れること。
		// 見た目と判定が食い違わないようにするため。
		std::array<float, kOcclusionSlots> occlusionDistances{};
	};

	// 値を詰める前に必ず通す。NaN や範囲外を潰す。
	ENGINECORE_API Indicator Sanitize(Indicator indicator) noexcept;

	// 毎フレーム、収集を始める前に呼ぶ。前フレームの内容を捨てる。
	ENGINECORE_API void BeginFrame() noexcept;
	// 1つ積む。kMaxIndicators を超えた分は無視される。
	ENGINECORE_API void Push(const Indicator& indicator) noexcept;

	ENGINECORE_API uint32_t GetCount() noexcept;
	// GetCount() 個ぶん有効。Application が描画時に読む。
	ENGINECORE_API const Indicator* GetData() noexcept;
}
